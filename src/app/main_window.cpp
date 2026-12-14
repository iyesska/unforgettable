#include "app/main_window.h"

#include "app/app_resources.h"
#include "core/filesystem/batch_rename.h"
#include "core/filesystem/drop_rules.h"
#include "core/filesystem/filter.h"
#include "core/filesystem/format_utils.h"
#include "core/filesystem/path_utils.h"
#include "platform/windows/archive.h"
#include "platform/windows/clipboard.h"
#include "platform/windows/file_clipboard.h"
#include "platform/windows/file_drag.h"
#include "platform/windows/file_operations.h"
#include "platform/windows/shell_actions.h"
#include "platform/windows/shell_dialogs.h"
#include "platform/windows/system_theme.h"
#include "platform/windows/win32_error.h"
#include "ui/rendering/icons.h"

#include <dwmapi.h>
#include <dbt.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace uf::app {
namespace {

constexpr wchar_t kWindowClass[] = L"Unforgettable.Native.Window";
// WM_COPYDATA id for a folder or file rename that other Unforgettable windows
// should apply to their own tabs, histories, favorites and rename history.
constexpr ULONG_PTR kPathRenameCopyData = 0x55465231; // "UFR1"
constexpr UINT kCaretTimerId = 1;
constexpr UINT kMetricsTimerId = 2;
constexpr UINT kStatusTimerId = 3;
constexpr UINT kDropRefreshTimerId = 4;
constexpr UINT kDrivesRefreshTimerId = 5;
constexpr UINT kSpringOpenTimerId = 6;
constexpr UINT kSearchTimerId = 7;
// Timer ids are per window, so each purpose needs its own. Sharing one with the
// drive-refresh or spring-open timers made a directory notification run the
// wrong handler and the list never refreshed.
constexpr UINT kWatchTimerId = 8;
constexpr UINT kSecondaryWatchTimerId = 9;
constexpr UINT kTooltipTimerId = 10;
constexpr UINT kCaretIntervalMs = 530;
constexpr UINT kMetricsIntervalMs = 2000;
constexpr UINT kStatusMessageMs = 3200;
constexpr UINT kDropRefreshDelayMs = 700;
constexpr UINT kSpringOpenDelayMs = 800;
constexpr UINT kSearchDebounceMs = 250;
constexpr UINT kWatchDebounceMs = 350;
constexpr UINT kTooltipDelayMs = 550;
constexpr float kTooltipMaxWidth = 520.0f;
constexpr float kPaneHeaderHeight = 34.0f;
constexpr float kPaneMinWidth = 260.0f;
constexpr float kPaneGutter = 8.0f;
constexpr float kSidebarMinWidth = 190.0f;
constexpr float kSidebarMaxWidth = 520.0f;

constexpr int kCommandThemeSystem = 1001;
constexpr int kCommandThemeLight = 1002;
constexpr int kCommandThemeDark = 1003;
constexpr int kCommandToggleHidden = 1010;
constexpr int kCommandToggleSystem = 1011;
constexpr int kCommandToggleFoldersFirst = 1012;
constexpr int kCommandSortName = 1013;
constexpr int kCommandSortType = 1014;
constexpr int kCommandSortSize = 1015;
constexpr int kCommandSortDate = 1016;
constexpr int kCommandSortDirection = 1017;
constexpr int kCommandOpenSettingsFolder = 1020;
constexpr int kCommandOpenReleases = 1021;
constexpr int kCommandLanguageSystem = 1030;
constexpr int kCommandLanguageEnglish = 1031;
constexpr int kCommandLanguageSpanish = 1032;

constexpr int kCommandContextOpen = 2001;
constexpr int kCommandContextReveal = 2002;
constexpr int kCommandContextCopyPath = 2003;
constexpr int kCommandContextProperties = 2004;
constexpr int kCommandContextCut = 2005;
constexpr int kCommandContextCopy = 2006;
constexpr int kCommandContextRename = 2007;
constexpr int kCommandContextDelete = 2008;
constexpr int kCommandContextFavorite = 2009;
constexpr int kCommandContextUnfavorite = 2010;
constexpr int kCommandContextOpenTab = 2011;
constexpr int kCommandContextOpenWith = 2012;
constexpr int kCommandContextOpenParent = 2019;
constexpr int kCommandContextExtractTo = 2020;
constexpr int kCommandContextExtractItemsTo = 2021;
constexpr int kCommandContextShortcut = 2013;
constexpr int kCommandContextDeletePermanent = 2014;
constexpr int kCommandContextOpenSplit = 2015;
constexpr int kCommandContextQuickLook = 2016;
constexpr int kCommandContextExtract = 2017;
constexpr int kCommandContextExtractItems = 2018;
constexpr int kCommandContextCompress = 2022;
constexpr int kCommandContextOpenWindow = 2023;
constexpr int kCommandContextTerminal = 2024;
constexpr int kCommandContextPasteInto = 2025;
constexpr int kCommandContextCopyTo = 2026;
constexpr int kCommandContextMoveTo = 2027;

constexpr int kCommandBackgroundRefresh = 2101;
constexpr int kCommandBackgroundReveal = 2102;
constexpr int kCommandBackgroundCopyPath = 2103;
constexpr int kCommandBackgroundNewFolder = 2104;
constexpr int kCommandBackgroundPaste = 2105;
constexpr int kCommandBackgroundFavorite = 2106;
constexpr int kCommandBackgroundUnfavorite = 2107;
constexpr int kCommandBackgroundNewTextFile = 2108;
constexpr int kCommandBackgroundOpenTab = 2109;
constexpr int kCommandBackgroundSplit = 2110;
constexpr int kCommandBackgroundNewWindow = 2111;
constexpr int kCommandBackgroundSearch = 2113;
constexpr int kCommandBackgroundExitSearch = 2114;
constexpr int kCommandBackgroundSearchContents = 2115;
constexpr int kCommandBackgroundExtractAllTo = 2116;
constexpr int kCommandBackgroundExtractAll = 2112;
constexpr int kCommandBackgroundTerminal = 2117;
constexpr int kCommandBackgroundProperties = 2118;
constexpr int kCommandBackgroundUndo = 2119;
constexpr int kCommandBackgroundRedo = 2120;

constexpr int kCommandHiddenCrumbBase = 2500;
constexpr int kCommandEditAddress = 2600;
constexpr int kCommandHistoryBase = 2800;
constexpr int kCommandToggleTypeColumn = 2700;
constexpr int kCommandToggleDateColumn = 2701;
constexpr int kCommandResetColumnWidths = 2702;
constexpr int kCommandToggleSizeColumn = 2703;
constexpr int kCommandToggleSidebar = 2704;

constexpr int kCommandSidebarOpen = 2201;
constexpr int kCommandSidebarOpenTab = 2202;
constexpr int kCommandSidebarNewWindow = 2203;
constexpr int kCommandSidebarFavorite = 2204;
constexpr int kCommandSidebarUnfavorite = 2205;
constexpr int kCommandSidebarReveal = 2206;
constexpr int kCommandSidebarCopyPath = 2207;
constexpr int kCommandSidebarProperties = 2208;
constexpr int kCommandSidebarFavoriteUp = 2209;
constexpr int kCommandSidebarFavoriteDown = 2210;
constexpr int kCommandSidebarSplit = 2211;
constexpr int kCommandSidebarPaste = 2212;

constexpr int kCommandTabClose = 2301;
constexpr int kCommandTabCloseOthers = 2302;
constexpr int kCommandTabCloseRight = 2303;
constexpr int kCommandTabDuplicate = 2304;
constexpr int kCommandTabNewWindow = 2305;
constexpr int kCommandTabSplit = 2306;
constexpr int kCommandTabReopen = 2307;
constexpr int kCommandTabMoveLeft = 2308;
constexpr int kCommandTabMoveRight = 2309;

constexpr int kCommandNetworkServerBase = 3000;
constexpr int kCommandNetworkRefresh = 3900;

constexpr wchar_t kNetworkRootPath[] = L"\\\\";
constexpr wchar_t kReleasesUrl[] = L"https://github.com/iyesska/unforgettable/releases/latest";

constexpr DWORD kDwmUseImmersiveDarkMode = 20;
constexpr DWORD kDwmWindowCornerPreference = 33;

/// Menu commands that publish a checkable state through TogglePattern.
bool is_toggle_command(int id) {
    switch (id) {
    case kCommandThemeSystem:
    case kCommandThemeLight:
    case kCommandThemeDark:
    case kCommandToggleHidden:
    case kCommandToggleSystem:
    case kCommandToggleFoldersFirst:
    case kCommandSortName:
    case kCommandSortType:
    case kCommandSortSize:
    case kCommandSortDate:
    case kCommandSortDirection:
    case kCommandLanguageSystem:
    case kCommandLanguageEnglish:
    case kCommandLanguageSpanish:
    case kCommandToggleTypeColumn:
    case kCommandToggleDateColumn:
    case kCommandToggleSizeColumn:
    case kCommandToggleSidebar:
    case kCommandBackgroundSearchContents:
        return true;
    default:
        return false;
    }
}

ui::Icon icon_for_place(const std::wstring& id) {
    if (id == L"home") {
        return ui::Icon::Home;
    }
    if (id == L"desktop") {
        return ui::Icon::Desktop;
    }
    if (id == L"downloads") {
        return ui::Icon::Downloads;
    }
    if (id == L"documents") {
        return ui::Icon::Documents;
    }
    if (id == L"pictures") {
        return ui::Icon::Pictures;
    }
    if (id == L"music") {
        return ui::Icon::Music;
    }
    if (id == L"videos") {
        return ui::Icon::Videos;
    }
    if (id == L"onedrive") {
        return ui::Icon::Cloud;
    }
    return ui::Icon::Folder;
}

bool register_window_class(HINSTANCE instance, std::wstring& error) {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_DBLCLKS;
    window_class.lpfnWndProc = &MainWindow::WindowProc;
    window_class.hInstance = instance;
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_UNFORGETTABLE_ICON));
    window_class.hIconSm = window_class.hIcon;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = kWindowClass;

    if (RegisterClassExW(&window_class) == 0) {
        if (GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            return true;
        }
        error = core::tr(L"The window class could not be registered ({}).",
                         { platform::format_win32_error(GetLastError()) });
        return false;
    }
    return true;
}

struct PathRenameBroadcast {
    HWND sender = nullptr;
    COPYDATASTRUCT* data = nullptr;
    int sent = 0;
};

BOOL CALLBACK send_path_rename_proc(HWND window, LPARAM parameter) {
    auto* broadcast = reinterpret_cast<PathRenameBroadcast*>(parameter);
    if (window == broadcast->sender || IsWindowVisible(window) == FALSE) {
        return TRUE;
    }
    wchar_t class_name[64]{};
    if (GetClassNameW(window, class_name, 64) == 0 ||
        wcscmp(class_name, kWindowClass) != 0) {
        return TRUE;
    }
    DWORD_PTR result = 0;
    SendMessageTimeoutW(window, WM_COPYDATA, reinterpret_cast<WPARAM>(broadcast->sender),
                        reinterpret_cast<LPARAM>(broadcast->data),
                        SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &result);
    ++broadcast->sent;
    return broadcast->sent < 16;
}

/// Tells every other Unforgettable window that `old_path` became `new_path`.
/// The payload is two null-terminated wide strings, copied by the system for
/// each receiver, so the sender's buffer only has to live through the call.
void notify_other_windows_of_rename(HWND sender, std::wstring_view old_path,
                                    std::wstring_view new_path) {
    if (sender == nullptr || old_path.empty() || new_path.empty()) {
        return;
    }
    std::wstring payload;
    payload.reserve(old_path.size() + new_path.size() + 2);
    payload.append(old_path);
    payload.push_back(L'\0');
    payload.append(new_path);
    payload.push_back(L'\0');

    COPYDATASTRUCT data{};
    data.dwData = kPathRenameCopyData;
    data.cbData = static_cast<DWORD>(payload.size() * sizeof(wchar_t));
    data.lpData = payload.data();

    PathRenameBroadcast broadcast{ sender, &data, 0 };
    EnumWindows(&send_path_rename_proc, reinterpret_cast<LPARAM>(&broadcast));
}

bool parse_path_rename_notice(const COPYDATASTRUCT& data, std::wstring& old_path,
                              std::wstring& new_path) {
    if (data.dwData != kPathRenameCopyData || data.lpData == nullptr ||
        data.cbData < 4U * sizeof(wchar_t) || data.cbData % sizeof(wchar_t) != 0) {
        return false;
    }
    const auto* text = static_cast<const wchar_t*>(data.lpData);
    const std::size_t count = data.cbData / sizeof(wchar_t);
    std::size_t separator = 0;
    while (separator < count && text[separator] != L'\0') {
        ++separator;
    }
    if (separator == 0 || separator + 2 >= count) {
        return false;
    }
    std::size_t end = separator + 1;
    while (end < count && text[end] != L'\0') {
        ++end;
    }
    if (end == separator + 1 || end >= count) {
        return false;
    }
    old_path.assign(text, separator);
    new_path.assign(text + separator + 1, end - separator - 1);
    return true;
}

ui::Modifiers current_modifiers() {
    return ui::Modifiers{
        (GetKeyState(VK_SHIFT) & 0x8000) != 0,
        (GetKeyState(VK_CONTROL) & 0x8000) != 0,
        (GetKeyState(VK_MENU) & 0x8000) != 0,
    };
}

D2D1_COLOR_F with_alpha(D2D1_COLOR_F color, float alpha) {
    color.a *= alpha;
    return color;
}

std::wstring entry_full_path(const std::wstring& folder, const core::FileEntry& entry) {
    return core::join_path(folder, entry.name);
}

std::uint32_t stable_name_hash(std::wstring_view text) {
    std::uint32_t hash = 2166136261U;
    for (const wchar_t character : text) {
        hash ^= static_cast<std::uint32_t>(character);
        hash *= 16777619U;
    }
    return hash;
}

bool parse_number(std::wstring_view text, std::size_t& value, std::size_t& consumed) {
    value = 0;
    consumed = 0;
    while (consumed < text.size() && text[consumed] >= L'0' && text[consumed] <= L'9') {
        value = value * 10 + static_cast<std::size_t>(text[consumed] - L'0');
        ++consumed;
    }
    return consumed > 0;
}

struct AccessibilityActionRequest {
    std::wstring id;
    platform::AccessibilityAction action = platform::AccessibilityAction::Invoke;
    std::wstring value;
};

platform::AccessibilityNode accessibility_item(std::wstring id, std::wstring name,
                                               CONTROLTYPEID type, RECT bounds) {
    platform::AccessibilityNode node;
    node.id = std::move(id);
    node.name = std::move(name);
    node.control_type = type;
    node.bounds = bounds;
    return node;
}

std::wstring item_count_label(std::size_t count) {
    return core::format_item_count(count);
}

bool is_path_within(const std::wstring& child, const std::wstring& parent) {
    if (child.size() <= parent.size() || parent.empty()) {
        return false;
    }
    if (CompareStringOrdinal(child.c_str(), static_cast<int>(parent.size()), parent.c_str(),
                             static_cast<int>(parent.size()), TRUE) != CSTR_EQUAL) {
        return false;
    }
    return parent.back() == L'\\' || child[parent.size()] == L'\\';
}

bool is_zip_file(const std::wstring& name) {
    constexpr std::size_t kZipExtensionLength = 4;
    if (name.size() <= kZipExtensionLength) {
        return false;
    }
    const wchar_t* extension = name.c_str() + name.size() - kZipExtensionLength;
    return CompareStringOrdinal(extension, static_cast<int>(kZipExtensionLength), L".zip",
                                static_cast<int>(kZipExtensionLength), TRUE) == CSTR_EQUAL;
}

/// Resolves a folder, archive folder or network root that the window can open.
/// A real file resolves to its parent folder.
std::wstring resolve_openable_folder(const std::wstring& input) {
    const std::wstring normalized = core::normalize_path(input);
    if (normalized.empty()) {
        return {};
    }
    if (platform::locate_archive(normalized).valid()) {
        return normalized;
    }
    if (platform::is_network_server_path(normalized)) {
        return normalized;
    }
    const DWORD attributes = GetFileAttributesW(normalized.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return {};
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return normalized;
    }
    return core::parent_path(normalized);
}

} // namespace

MainWindow::MainWindow() = default;

MainWindow::~MainWindow() {
    if (thumbnail_loader_) {
        thumbnail_loader_->Stop();
    }
    if (network_discovery_) {
        network_discovery_->Stop();
    }
    if (preview_loader_) {
        preview_loader_->Stop();
    }
    if (completion_loader_) {
        completion_loader_->Stop();
    }
    if (window_ != nullptr && IsWindow(window_) != FALSE) {
        DestroyWindow(window_);
    }
    window_ = nullptr;
    for (TabState& tab : tabs_) {
        if (tab.loader) {
            tab.loader->Stop();
        }
    }
    tabs_.clear();
}

bool MainWindow::Create(HINSTANCE instance, std::wstring initial_path, int show_command,
                        bool child_window, std::wstring& error) {
    instance_ = instance;
    initial_path_ = std::move(initial_path);
    persist_session_ = !child_window;
    settings_path_ = core::default_settings_path();
    settings_ = core::load_settings(settings_path_);
    core::set_language(settings_.language);
    sort_ = settings_.sort;
    sidebar_visible_ = settings_.sidebar_visible;
    sidebar_width_dip_ = settings_.sidebar_width_dip;

    if (!register_window_class(instance, error)) {
        return false;
    }

    const UINT system_dpi = GetDpiForSystem();
    const float scale = static_cast<float>(system_dpi) / 96.0f;

    RECT work_area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
    const int work_width = std::max(1L, work_area.right - work_area.left);
    const int work_height = std::max(1L, work_area.bottom - work_area.top);

    int width_dip = settings_.window_width_dip > 0 ? settings_.window_width_dip : 1280;
    int height_dip = settings_.window_height_dip > 0 ? settings_.window_height_dip : 820;
    const int available_width_dip =
        std::max(640, static_cast<int>(static_cast<float>(work_width) / scale) - 32);
    const int available_height_dip =
        std::max(480, static_cast<int>(static_cast<float>(work_height) / scale) - 32);
    width_dip = std::clamp(width_dip, 640, available_width_dip);
    height_dip = std::clamp(height_dip, 480, available_height_dip);

    const int window_width = std::max(320, MulDiv(width_dip, static_cast<int>(system_dpi), 96));
    const int window_height = std::max(240, MulDiv(height_dip, static_cast<int>(system_dpi), 96));
    int window_x = work_area.left + std::max(0, (work_width - window_width) / 2);
    int window_y = work_area.top + std::max(0, (work_height - window_height) / 2);
    if (settings_.has_window_position) {
        // A saved monitor may have been removed or rearranged, so the position
        // is only kept when it still lands on a monitor and is then clamped
        // into that monitor's work area.
        RECT target{ settings_.window_x, settings_.window_y,
                     settings_.window_x + window_width,
                     settings_.window_y + window_height };
        HMONITOR monitor = MonitorFromRect(&target, MONITOR_DEFAULTTONULL);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (monitor != nullptr && GetMonitorInfoW(monitor, &info) != FALSE) {
            const int work_left = static_cast<int>(info.rcWork.left);
            const int work_top = static_cast<int>(info.rcWork.top);
            const int max_x =
                std::max(work_left, static_cast<int>(info.rcWork.right) - window_width);
            const int max_y =
                std::max(work_top, static_cast<int>(info.rcWork.bottom) - window_height);
            window_x = std::clamp(settings_.window_x, work_left, max_x);
            window_y = std::clamp(settings_.window_y, work_top, max_y);
        }
    }

    // A resizable popup frame gives us native resizing, snapping, shadows and
    // taskbar behavior without ever drawing Windows' own caption bar.
    constexpr DWORD kWindowStyle = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX |
                                   WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
    window_ = CreateWindowExW(WS_EX_APPWINDOW, kWindowClass, L"Unforgettable", kWindowStyle,
                              window_x, window_y, window_width, window_height, nullptr, nullptr,
                              instance, this);
    if (window_ == nullptr) {
        error = core::tr(L"The main window could not be created ({}).",
                         { platform::format_win32_error(GetLastError()) });
        return false;
    }

    SetWindowLongPtrW(window_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    if (!initialize(error)) {
        DestroyWindow(window_);
        window_ = nullptr;
        return false;
    }

    if (settings_.maximized) {
        ShowWindow(window_, SW_SHOWMAXIMIZED);
    } else {
        ShowWindow(window_, show_command == SW_SHOWDEFAULT ? SW_SHOWNORMAL : show_command);
    }
    UpdateWindow(window_);
    return true;
}

int MainWindow::Run() {
    MSG message{};
    int result = 0;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) != 0) {
        if (result == -1) {
            return 1;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

LRESULT CALLBACK MainWindow::WindowProc(HWND window, UINT message, WPARAM wparam,
                                        LPARAM lparam) {
    MainWindow* self =
        reinterpret_cast<MainWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<MainWindow*>(create->lpCreateParams);
        if (self != nullptr) {
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
    }
    if (self == nullptr) {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    return self->HandleMessage(message, wparam, lparam);
}

bool MainWindow::initialize(std::wstring& error) {
    if (!renderer_.Initialize(window_, error)) {
        return false;
    }

    apply_theme();
    split_ratio_ =
        std::clamp(static_cast<float>(settings_.split_ratio_percent) / 100.0f, 0.2f, 0.8f);
    places_ = platform::load_user_places();
    drives_ = platform::enumerate_drives();
    initialize_sidebar();
    initialize_callbacks();
    initialize_drag_drop();
    metrics_.Sample();
    layout();

    std::vector<std::wstring> initial_paths;
    if (!initial_path_.empty()) {
        initial_paths.push_back(resolve_initial_path());
    } else if (!settings_.open_tabs.empty()) {
        initial_paths = settings_.open_tabs;
    } else {
        initial_paths.push_back(resolve_initial_path());
    }

    tabs_.clear();
    for (const std::wstring& path : initial_paths) {
        if (path.empty()) {
            continue;
        }
        TabState tab;
        tab.path = path;
        tab.history.Reset(path);
        tab.loader = std::make_unique<services::DirectoryLoader>(window_, kDirectoryMessage);
        tabs_.push_back(std::move(tab));
    }
    if (tabs_.empty()) {
        TabState tab;
        tab.path = resolve_initial_path();
        tab.history.Reset(tab.path);
        tab.loader = std::make_unique<services::DirectoryLoader>(window_, kDirectoryMessage);
        tabs_.push_back(std::move(tab));
    }

    watcher_ = std::make_unique<services::DirectoryWatcher>(window_, kDirectoryChangedMessage);
    secondary_watcher_ =
        std::make_unique<services::DirectoryWatcher>(window_, kSecondaryDirectoryChangedMessage);
    preview_loader_ = std::make_unique<services::PreviewLoader>(window_, kPreviewReadyMessage);
    thumbnail_loader_ = std::make_unique<services::ThumbnailLoader>(window_, kThumbnailMessage);
    network_discovery_ = std::make_unique<services::NetworkDiscovery>(window_, kNetworkMessage);
    completion_loader_ =
        std::make_unique<services::DirectoryLoader>(window_, kCompletionMessage);
    active_tab_ = 0;
    const std::size_t restored_active =
        std::min(static_cast<std::size_t>(std::max(0, settings_.active_tab)),
                 tabs_.size() - 1);
    initialized_ = true;
    initialize_sidebar();

    SetTimer(window_, kCaretTimerId, kCaretIntervalMs, nullptr);
    SetTimer(window_, kMetricsTimerId, kMetricsIntervalMs, nullptr);

    activate_tab(restored_active, false);
    // A file passed as a path argument opens its folder with that file
    // selected, matching how Explorer treats a path argument.
    if (!initial_path_.empty()) {
        const std::wstring normalized = core::normalize_path(initial_path_);
        const DWORD attributes =
            normalized.empty() ? INVALID_FILE_ATTRIBUTES
                               : GetFileAttributesW(normalized.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
            !platform::locate_archive(normalized).valid()) {
            pending_select_name_ = core::file_name(normalized);
        }
    }
    restore_split_view();
    return true;
}

void MainWindow::initialize_callbacks() {
    ui::TitleBar::Callbacks title_callbacks;
    title_callbacks.minimize = [this] { ShowWindow(window_, SW_MINIMIZE); };
    title_callbacks.toggle_maximize = [this] {
        ShowWindow(window_, IsZoomed(window_) != FALSE ? SW_RESTORE : SW_MAXIMIZE);
    };
    title_callbacks.close = [this] { PostMessageW(window_, WM_CLOSE, 0, 0); };
    title_bar_.SetCallbacks(std::move(title_callbacks));

    ui::TabStrip::Callbacks tab_callbacks;
    tab_callbacks.select_tab = [this](std::size_t index) { activate_tab(index, true); };
    tab_callbacks.close_tab = [this](std::size_t index) { close_tab(index); };
    tab_callbacks.new_tab = [this] { create_new_tab(); };
    tab_callbacks.move_tab = [this](std::size_t from, std::size_t to) {
        move_tab(from, to);
    };
    tab_callbacks.context_menu = [this](std::size_t index, D2D1_POINT_2F anchor) {
        show_tab_menu(index, anchor);
    };
    tab_strip_.SetCallbacks(std::move(tab_callbacks));

    ui::Toolbar::Callbacks toolbar_callbacks;
    toolbar_callbacks.back = [this] { go_back(); };
    toolbar_callbacks.forward = [this] { go_forward(); };
    toolbar_callbacks.back_history = [this](D2D1_POINT_2F anchor) {
        show_history_menu(focused_pane(), false, anchor);
    };
    toolbar_callbacks.forward_history = [this](D2D1_POINT_2F anchor) {
        show_history_menu(focused_pane(), true, anchor);
    };
    toolbar_callbacks.up = [this] { go_up(); };
    toolbar_callbacks.refresh = [this] { refresh(); };
    toolbar_callbacks.navigate = [this](const std::wstring& path) { navigate_to(path, true); };
    toolbar_callbacks.hidden_crumbs = [this](D2D1_RECT_F rect) {
        show_hidden_crumbs_menu(rect);
    };
    toolbar_callbacks.settings = [this] { show_settings_menu(); };
    toolbar_callbacks.toggle_split = [this] { toggle_split(); };
    toolbar_callbacks.editing_changed = [this](bool editing) { handle_editing_changed(editing); };
    toolbar_callbacks.filter_changed = [this](const std::wstring& filter) {
        apply_filter(focused_pane(), filter);
    };
    toolbar_callbacks.path_edited = [this](const std::wstring&) { request_path_completion(); };
    toolbar_.SetCallbacks(std::move(toolbar_callbacks));
    quick_look_.SetOpenCallback([this] { activate_quick_look(); });

    ui::Sidebar::Callbacks sidebar_callbacks;
    sidebar_callbacks.open_path = [this](const std::wstring& path) {
        if (path == kNetworkRootPath) {
            POINT cursor{};
            if (GetCursorPos(&cursor) != FALSE && window_ != nullptr &&
                ScreenToClient(window_, &cursor) != FALSE) {
                const float scale = dip_scale();
                show_network_menu(D2D1::Point2F(static_cast<float>(cursor.x) / scale,
                                               static_cast<float>(cursor.y) / scale));
            }
            return;
        }
        navigate_to(path, true);
    };
    sidebar_callbacks.context_menu =
        [this](const std::wstring& path, D2D1_POINT_2F anchor) {
            if (path == kNetworkRootPath) {
                show_network_menu(anchor);
                return;
            }
            show_sidebar_menu(path, anchor);
        };
    sidebar_.SetCallbacks(std::move(sidebar_callbacks));

    configure_list_callbacks(file_list_, Pane::Primary);
    configure_list_callbacks(secondary_list_, Pane::Secondary);
    file_list_.SetColumnVisibility(settings_.show_type_column, settings_.show_date_column,
                                   settings_.show_size_column);
    secondary_list_.SetColumnVisibility(settings_.show_type_column,
                                        settings_.show_date_column,
                                        settings_.show_size_column);

    ui::PopupMenu::Callbacks popup_callbacks;
    popup_callbacks.command = [this](int command) { handle_command(command); };
    popup_callbacks.dismissed = [this] {
        context_entries_.clear();
        context_base_path_.clear();
        sync_popup_accessibility();
        invalidate_all();
    };
    popup_.SetCallbacks(std::move(popup_callbacks));
}

void MainWindow::configure_list_callbacks(ui::FileListView& list, Pane pane) {
    ui::FileListView::Callbacks list_callbacks;
    list_callbacks.open_entry = [this, pane](const core::FileEntry& entry) {
        open_entry(pane, entry);
    };
    list_callbacks.context_menu =
        [this, pane](const std::vector<const core::FileEntry*>& entries) {
            context_entries_ = entries;
            context_pane_ = pane;
            context_base_path_ = path_for(pane);
            show_context_menu(context_anchor_);
        };
    list_callbacks.sort_requested = [this, pane](core::SortKey key) { sort_by(pane, key); };
    list_callbacks.retry = [this, pane] { refresh_pane(pane); };
    list_callbacks.selection_changed = [this, pane] { on_selection_changed(pane); };
    list_callbacks.renaming_changed = [this, pane](bool) {
        notify_accessibility_structure(pane == Pane::Primary ? L"pane.primary.list"
                                                             : L"pane.secondary.list");
        notify_accessibility_focus();
        invalidate_all();
    };
    list_callbacks.rename_committed =
        [this, pane](const core::FileEntry& entry, const std::wstring& new_name) {
            rename_entry(pane, entry, new_name);
        };
    list_callbacks.batch_rename_committed =
        [this, pane](const std::vector<const core::FileEntry*>& entries,
                     const std::wstring& base, const std::wstring& anchor_name) {
            batch_rename_entries(pane, entries, base, anchor_name);
        };
    list_callbacks.column_widths_changed =
        [this, pane](const ui::FileListView::ColumnWidths& widths) {
            remember_folder_view(path_for(pane), widths);
        };
    list.SetThumbnailRequest([this](std::wstring path) {
        if (thumbnail_loader_) {
            thumbnail_loader_->Request(std::move(path));
        }
    });
    list.SetCallbacks(std::move(list_callbacks));
}

void MainWindow::on_selection_changed(Pane pane) {
    if (quick_look_.visible() && pane == focused_pane()) {
        update_quick_look();
    }
    if (accessibility_ != nullptr) {
        const std::wstring list_id =
            pane == Pane::Primary ? L"pane.primary.list" : L"pane.secondary.list";
        ui::FileListView& list = list_for(pane);
        std::vector<std::wstring> selected_ids;
        for (const std::size_t row : list.selected_rows()) {
            if (const core::FileEntry* entry = list.row_entry(row)) {
                selected_ids.push_back(accessibility_entry_id(pane, row, entry->name));
            }
        }
        std::optional<std::wstring> focused_id;
        if (focus_ == FocusArea::List && active_pane_ == pane) {
            if (const std::optional<std::size_t> row = list.focused_row()) {
                if (const core::FileEntry* entry = list.row_entry(*row)) {
                    focused_id = accessibility_entry_id(pane, *row, entry->name);
                }
            }
        }
        accessibility_->NotifySelectionChanged(list_id, std::move(selected_ids),
                                               std::move(focused_id));
    }
    if (accessibility_ != nullptr) {
        notify_accessibility_name(L"status", ui::StatusBar::Describe(build_status_info()));
    }
    invalidate_all();
}

void MainWindow::open_quick_look() {
    hide_tooltip();
    ui::FileListView& list = list_for(focused_pane());
    if (!list.has_selection()) {
        show_status_message(core::tr(L"Select a file or folder to preview."));
        return;
    }
    update_quick_look();
}

void MainWindow::close_quick_look() {
    if (!quick_look_.visible()) {
        return;
    }
    quick_look_.Hide();
    ++preview_generation_;
    if (preview_loader_) {
        preview_loader_->Cancel();
    }
    notify_accessibility_structure(L"root");
    invalidate_all();
}

void MainWindow::activate_quick_look() {
    if (!quick_look_.can_open()) {
        return;
    }
    ui::FileListView& list = list_for(focused_pane());
    const std::vector<const core::FileEntry*> entries = list.selected_entries();
    if (entries.size() != 1 || entries.front() == nullptr) {
        return;
    }
    // Copy the entry because opening may reload the pane and replace the
    // listing that owns it.
    const core::FileEntry entry = *entries.front();
    close_quick_look();
    open_entry(focused_pane(), entry);
}

void MainWindow::update_quick_look() {
    ui::FileListView& list = list_for(focused_pane());
    const std::vector<const core::FileEntry*> entries = list.selected_entries();
    if (entries.empty()) {
        close_quick_look();
        return;
    }
    if (entries.size() > 1) {
        const bool includes_folders =
            std::any_of(entries.begin(), entries.end(),
                        [](const core::FileEntry* entry) {
                            return entry != nullptr && entry->is_directory;
                        });
        quick_look_.ShowSelection(entries.size(), list.selected_bytes(), includes_folders);
        ++preview_generation_;
        if (preview_loader_) {
            preview_loader_->Cancel();
        }
        notify_accessibility_structure(L"root");
        invalidate_all();
        return;
    }

    const core::FileEntry& entry = *entries.front();
    std::wstring path = entry_full_path(path_for(focused_pane()), entry);
    const std::wstring search_query =
        search_active_for(focused_pane()) && !tabs_.empty() ? tabs_[active_tab_].search_query
                                                            : std::wstring();
    if (quick_look_.path() == path && quick_look_.search_query() == search_query) {
        return;
    }
    quick_look_.ShowEntry(entry, path, search_query);
    ++preview_generation_;
    if (preview_loader_) {
        preview_loader_->Request(std::move(path), entry.is_directory, preview_generation_);
    }
    notify_accessibility_structure(L"root");
    invalidate_all();
}

void MainWindow::initialize_drag_drop() {
    platform::cleanup_stale_drag_directories();
    platform::FileDropCallbacks callbacks;
    callbacks.resolve_target = [this](POINT screen) { return drop_target_at(screen); };
    callbacks.hover_changed = [this](const std::wstring& destination) {
        on_drop_hover(destination);
    };
    callbacks.drop = [this](const std::vector<std::wstring>& sources,
                            const std::wstring& destination, bool move) {
        on_files_dropped(sources, destination, move);
    };

    std::wstring error;
    if (!platform::register_file_drop_target(window_, std::move(callbacks), error)) {
        show_status_message(core::tr(L"Drag and drop is unavailable. {}", { error }));
    } else {
        drop_registered_ = true;
    }
}

void MainWindow::initialize_accessibility() {
    if (accessibility_ != nullptr) {
        return;
    }
    ui_thread_id_ = GetCurrentThreadId();
    accessibility_ = platform::CreateAccessibilityProvider(
        window_, [this] { return build_accessibility_tree(); },
        [this](const std::wstring& id, platform::AccessibilityAction action,
               const std::wstring& value) {
            if (GetCurrentThreadId() == ui_thread_id_) {
                accessibility_action(id, action, value);
                return;
            }
            if (window_ == nullptr) {
                return;
            }
            auto request = std::make_unique<AccessibilityActionRequest>();
            request->id = id;
            request->action = action;
            request->value = value;
            SendMessageW(window_, kAccessibilityMessage, 0,
                         reinterpret_cast<LPARAM>(request.release()));
        });
}

RECT MainWindow::accessibility_bounds(D2D1_RECT_F bounds) const {
    RECT rect{};
    if (window_ == nullptr || bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
        return rect;
    }
    const float scale = dip_scale();
    POINT top_left{ static_cast<LONG>(std::lround(bounds.left * scale)),
                    static_cast<LONG>(std::lround(bounds.top * scale)) };
    POINT bottom_right{ static_cast<LONG>(std::lround(bounds.right * scale)),
                        static_cast<LONG>(std::lround(bounds.bottom * scale)) };
    ClientToScreen(window_, &top_left);
    ClientToScreen(window_, &bottom_right);
    return RECT{ top_left.x, top_left.y, bottom_right.x, bottom_right.y };
}

std::wstring MainWindow::accessibility_entry_id(Pane pane, std::size_t row,
                                                std::wstring_view name) const {
    std::wstring id =
        pane == Pane::Primary ? L"pane.primary.entry." : L"pane.secondary.entry.";
    id += std::to_wstring(row);
    id += L".";
    id += std::to_wstring(stable_name_hash(name));
    return id;
}

platform::AccessibilityNode MainWindow::build_accessibility_tree() const {
    using platform::AccessibilityNode;
    AccessibilityNode root;
    root.id = L"root";

    wchar_t title[512]{};
    if (window_ != nullptr) {
        GetWindowTextW(window_, title, 512);
    }
    root.name = title;
    root.help = current_path_;
    root.control_type = UIA_WindowControlTypeId;
    root.focusable = true;
    const bool window_focused = window_ != nullptr && GetFocus() == window_;
    root.focused = window_focused;

    RECT client{};
    if (window_ != nullptr) {
        GetClientRect(window_, &client);
        POINT top_left{ client.left, client.top };
        POINT bottom_right{ client.right, client.bottom };
        ClientToScreen(window_, &top_left);
        ClientToScreen(window_, &bottom_right);
        root.bounds = RECT{ top_left.x, top_left.y, bottom_right.x, bottom_right.y };
    }

    const auto title_button = [this](std::wstring id, std::wstring name, D2D1_RECT_F bounds) {
        AccessibilityNode node =
            accessibility_item(std::move(id), std::move(name), UIA_ButtonControlTypeId,
                               accessibility_bounds(bounds));
        node.invokable = true;
        node.focusable = true;
        return node;
    };
    const auto offscreen_in = [](const RECT& item, const RECT& clip) {
        return item.bottom <= clip.top || item.top >= clip.bottom || item.right <= clip.left ||
               item.left >= clip.right;
    };
    root.children.push_back(
        title_button(L"title.minimize", core::tr(L"Minimize"), title_bar_.minimize_rect()));
    root.children.push_back(title_button(
        L"title.maximize",
        IsZoomed(window_) != FALSE ? core::tr(L"Restore") : core::tr(L"Maximize"),
        title_bar_.maximize_rect()));
    root.children.push_back(
        title_button(L"title.close", core::tr(L"Close"), title_bar_.close_rect()));

    AccessibilityNode tabs;
    tabs.id = L"tabs";
    tabs.name = core::tr(L"Tabs");
    tabs.control_type = UIA_TabControlTypeId;
    tabs.bounds = accessibility_bounds(tab_strip_.bounds());
    tabs.selection_required = true;
    tabs.focusable = true;
    const std::size_t tab_count = std::min(tabs_.size(), tab_strip_.tab_count());
    for (std::size_t index = 0; index < tab_count; ++index) {
        const std::wstring& tab_path =
            index == active_tab_ ? current_path_ : tabs_[index].path;
        AccessibilityNode tab;
        tab.id = L"tab." + std::to_wstring(index);
        tab.name = tab_title(tab_path);
        tab.help = tab_path;
        tab.control_type = UIA_TabItemControlTypeId;
        tab.bounds = accessibility_bounds(tab_strip_.tab_rect(index));
        tab.offscreen = offscreen_in(tab.bounds, tabs.bounds);
        tab.selected = index == active_tab_;
        tab.selectable = true;
        tab.invokable = true;
        tab.focusable = true;
        tab.focused = window_focused && focus_ == FocusArea::Tabs && index == active_tab_;
        tab.position_in_set = static_cast<int>(index) + 1;
        tab.size_of_set = static_cast<int>(tab_count);
        tabs.children.push_back(std::move(tab));
    }
    if (tab_strip_.CanScrollLeft()) {
        tabs.children.push_back(title_button(L"tab.scroll-left",
                                              core::tr(L"Scroll tabs left"),
                                              tab_strip_.scroll_left_rect()));
    }
    if (tab_strip_.CanScrollRight()) {
        tabs.children.push_back(title_button(L"tab.scroll-right",
                                              core::tr(L"Scroll tabs right"),
                                              tab_strip_.scroll_right_rect()));
    }
    tabs.children.push_back(
        title_button(L"tab.new", core::tr(L"New tab"), tab_strip_.new_tab_rect()));
    root.children.push_back(std::move(tabs));

    AccessibilityNode toolbar;
    toolbar.id = L"toolbar";
    toolbar.name = core::tr(L"Toolbar");
    toolbar.control_type = UIA_ToolBarControlTypeId;
    toolbar.bounds = accessibility_bounds(toolbar_.bounds());
    for (const ui::Toolbar::AccessibilityButton& button : toolbar_.accessibility_buttons()) {
        AccessibilityNode node =
            accessibility_item(L"toolbar." + button.id, button.name, UIA_ButtonControlTypeId,
                               accessibility_bounds(button.rect));
        node.enabled = button.enabled;
        node.invokable = true;
        node.focusable = true;
        toolbar.children.push_back(std::move(node));
        if (button.id != L"refresh") {
            continue;
        }

        AccessibilityNode path =
            accessibility_item(L"toolbar.path", core::tr(L"Address"), UIA_EditControlTypeId,
                               accessibility_bounds(toolbar_.path_rect()));
        path.value = toolbar_.path_text();
        path.help = core::tr(
            L"Type a folder path. Matching subfolders appear below; press Down to choose one.");
        path.editable = true;
        path.focusable = true;
        path.focused = window_focused && focus_ == FocusArea::Path && toolbar_.IsEditing();
        toolbar.children.push_back(std::move(path));

        const std::vector<ui::Toolbar::AccessibilitySuggestion> suggestions =
            toolbar_.accessibility_suggestions();
        if (!suggestions.empty()) {
            AccessibilityNode list;
            list.id = L"toolbar.suggestions";
            list.name = core::tr(L"Path suggestions");
            list.control_type = UIA_ListControlTypeId;
            list.bounds = accessibility_bounds(toolbar_.suggestions_rect());
            list.focusable = false;
            list.selection_required = false;
            for (std::size_t index = 0; index < suggestions.size(); ++index) {
                AccessibilityNode suggestion = accessibility_item(
                    L"toolbar.suggestion." + std::to_wstring(index), suggestions[index].name,
                    UIA_ListItemControlTypeId, accessibility_bounds(suggestions[index].rect));
                suggestion.value = suggestions[index].path;
                suggestion.help = suggestions[index].path;
                suggestion.invokable = true;
                suggestion.selectable = true;
                suggestion.selected = suggestions[index].selected;
                suggestion.focusable = false;
                suggestion.position_in_set = static_cast<int>(index) + 1;
                suggestion.size_of_set = static_cast<int>(suggestions.size());
                list.children.push_back(std::move(suggestion));
            }
            toolbar.children.push_back(std::move(list));
        }

        if (!toolbar_.overflow_crumbs().empty()) {
            AccessibilityNode crumbs =
                accessibility_item(L"toolbar.crumbs", core::tr(L"Show hidden path segments"),
                                   UIA_ButtonControlTypeId,
                                   accessibility_bounds(toolbar_.overflow_rect()));
            crumbs.invokable = true;
            crumbs.focusable = true;
            toolbar.children.push_back(std::move(crumbs));
        }

        if (toolbar_.HasActiveFilter() || toolbar_.IsFiltering()) {
            AccessibilityNode filter =
                accessibility_item(L"toolbar.filter", core::tr(L"Filter"),
                                   UIA_EditControlTypeId,
                                   accessibility_bounds(toolbar_.filter_rect()));
            filter.value = toolbar_.filter_text();
            filter.help = core::tr(L"Filter this folder");
            filter.editable = true;
            filter.focusable = true;
            filter.focused = window_focused && focus_ == FocusArea::Path && toolbar_.IsFiltering();
            toolbar.children.push_back(std::move(filter));
        }
        if (toolbar_.HasActiveFilter()) {
            AccessibilityNode clear =
                accessibility_item(L"toolbar.clear-filter", core::tr(L"Clear filter"),
                                   UIA_ButtonControlTypeId,
                                   accessibility_bounds(toolbar_.clear_filter_rect()));
            clear.invokable = true;
            clear.focusable = true;
            toolbar.children.push_back(std::move(clear));
        }
    }
    root.children.push_back(std::move(toolbar));

    const auto same_path = [](const std::wstring& first, const std::wstring& second) {
        if (first.empty() || second.empty()) {
            return first.empty() && second.empty();
        }
        return CompareStringOrdinal(first.c_str(), static_cast<int>(first.size()),
                                    second.c_str(), static_cast<int>(second.size()),
                                    TRUE) == CSTR_EQUAL;
    };

    if (sidebar_visible_) {
        AccessibilityNode sidebar;
        sidebar.id = L"sidebar";
        sidebar.name = core::tr(L"Sidebar");
        sidebar.control_type = UIA_ListControlTypeId;
        sidebar.bounds = accessibility_bounds(sidebar_.bounds());
        sidebar.focusable = true;
        const std::wstring& sidebar_current = path_for(focused_pane());
        const std::vector<ui::SidebarItem>& places = sidebar_.items();
        for (std::size_t index = 0; index < places.size(); ++index) {
            AccessibilityNode item = accessibility_item(
                L"sidebar." + std::to_wstring(index), places[index].label,
                UIA_ListItemControlTypeId, accessibility_bounds(sidebar_.item_rect(index)));
            item.help = places[index].path;
            item.value = places[index].path;
            item.selectable = true;
            item.invokable = true;
            item.focusable = true;
            item.selected = same_path(places[index].path, sidebar_current);
            item.focused = window_focused && focus_ == FocusArea::Sidebar &&
                           sidebar_.focused_item() == static_cast<int>(index);
            item.offscreen = offscreen_in(item.bounds, sidebar.bounds);
            item.position_in_set = static_cast<int>(index) + 1;
            item.size_of_set = static_cast<int>(places.size());
            sidebar.children.push_back(std::move(item));
        }
        root.children.push_back(std::move(sidebar));
    }

    const auto add_pane_header = [&](Pane pane, D2D1_RECT_F bounds) {
        if (bounds.right <= bounds.left) {
            return;
        }
        AccessibilityNode header = accessibility_item(
            pane == Pane::Primary ? L"pane.primary.header" : L"pane.secondary.header",
            core::tr(pane == Pane::Primary ? L"Primary pane" : L"Secondary pane"),
            UIA_ButtonControlTypeId, accessibility_bounds(bounds));
        header.help = path_for(pane);
        header.selected = active_pane_ == pane;
        header.invokable = true;
        header.focusable = true;
        root.children.push_back(std::move(header));
    };
    if (split_visible_) {
        add_pane_header(Pane::Primary, primary_pane_bar_);
        add_pane_header(Pane::Secondary, secondary_pane_bar_);
    }

    const auto add_pane_list = [&](Pane pane) {
        const bool secondary = pane == Pane::Secondary;
        const ui::FileListView& list = list_for(pane);
        AccessibilityNode node;
        node.id = secondary ? L"pane.secondary.list" : L"pane.primary.list";
        node.name = path_for(pane);
        node.help = core::tr(L"File list");
        node.control_type = UIA_DataGridControlTypeId;
        node.bounds = accessibility_bounds(list.bounds());
        node.multi_select = true;
        node.focusable = true;
        node.scrollable = true;
        node.vertically_scrollable = list.can_scroll();
        node.vertical_scroll_percent = list.scroll_percent();
        node.vertical_view_size = list.view_percent();
        node.focused = window_focused && focus_ == FocusArea::List && active_pane_ == pane &&
                       !list.IsRenaming();

        int visible_columns = 0;
        for (std::size_t column = 0; column < list.column_count(); ++column) {
            if (list.column_visible(column)) {
                ++visible_columns;
            }
        }
        std::wstring sort_label;
        for (std::size_t column = 0; column < list.column_count(); ++column) {
            if (list.column_sort_key(column) == sort_.key) {
                sort_label = list.column_label(column);
                break;
            }
        }
        if (!sort_label.empty()) {
            node.item_status =
                sort_.ascending
                    ? core::tr(L"Sorted by {} ascending", { sort_label })
                    : core::tr(L"Sorted by {} descending", { sort_label });
        }

        const std::size_t row_count = list.row_count();
        node.grid = true;
        node.grid_row_count = static_cast<int>(row_count);
        node.grid_column_count = visible_columns;
        for (std::size_t row = 0; row < row_count; ++row) {
            const core::FileEntry* entry = list.row_entry(row);
            if (entry == nullptr) {
                continue;
            }
            AccessibilityNode item;
            item.id = accessibility_entry_id(pane, row, entry->name);
            item.name = entry->name;
            item.help = entry->type_label();
            if (!entry->is_directory) {
                item.help += L"  \u00B7  " + core::format_file_size(entry->size);
            }
            if (entry->last_write_ticks != 0) {
                item.help += L"  \u00B7  " + core::format_filetime(entry->last_write_ticks);
            }
            item.value = entry_full_path(path_for(pane), *entry);
            item.control_type = UIA_DataItemControlTypeId;
            item.bounds = accessibility_bounds(list.row_rect(row));
            item.offscreen = offscreen_in(item.bounds, node.bounds);
            item.selectable = true;
            item.invokable = true;
            item.focusable = true;
            item.scroll_item = true;
            item.grid_item = true;
            item.grid_item_row = static_cast<int>(row);
            item.grid_item_column = 0;
            item.grid_item_row_span = 1;
            item.grid_item_column_span = visible_columns;
            item.selected = list.row_selected(row);
            item.focused = window_focused && focus_ == FocusArea::List &&
                           active_pane_ == pane && list.row_focused(row) &&
                           !list.IsRenaming();
            item.position_in_set = static_cast<int>(row) + 1;
            item.size_of_set = static_cast<int>(row_count);
            node.children.push_back(std::move(item));
        }
        if (list.IsRenaming()) {
            AccessibilityNode editor =
                accessibility_item(L"rename.editor", core::tr(L"Rename"),
                                   UIA_EditControlTypeId,
                                   accessibility_bounds(list.rename_editor_bounds()));
            editor.value = list.rename_text();
            editor.help = core::tr(L"Rename");
            editor.editable = true;
            editor.focusable = true;
            editor.focused = window_focused && focus_ == FocusArea::List &&
                             active_pane_ == pane;
            node.children.push_back(std::move(editor));
        }

        // Column headers are real buttons: a screen reader can sort by any
        // visible column without opening the appearance menu.
        AccessibilityNode columns_group;
        columns_group.id = secondary ? L"pane.secondary.columns" : L"pane.primary.columns";
        columns_group.name = core::tr(L"Columns");
        columns_group.control_type = UIA_GroupControlTypeId;
        columns_group.bounds = accessibility_bounds(
            D2D1::RectF(list.bounds().left, list.bounds().top, list.bounds().right,
                        list.bounds().top + ui::kListHeaderHeight));
        int header_position = 0;
        for (std::size_t column = 0; column < list.column_count(); ++column) {
            if (!list.column_visible(column)) {
                continue;
            }
            AccessibilityNode header;
            header.id = (secondary ? L"pane.secondary.column." : L"pane.primary.column.") +
                        std::to_wstring(column);
            header.name = list.column_label(column);
            header.position_in_set = ++header_position;
            header.size_of_set = visible_columns;
            switch (list.column_sort_key(column)) {
            case core::SortKey::Name:
                header.help = core::tr(L"Sort by name");
                break;
            case core::SortKey::Type:
                header.help = core::tr(L"Sort by type");
                break;
            case core::SortKey::Size:
                header.help = core::tr(L"Sort by size");
                break;
            case core::SortKey::DateModified:
                header.help = core::tr(L"Sort by date modified");
                break;
            }
            header.control_type = UIA_ButtonControlTypeId;
            header.bounds = accessibility_bounds(list.column_rect(column));
            if (list.column_sort_key(column) == sort_.key) {
                header.item_status = sort_.ascending ? core::tr(L"Sorted ascending")
                                                     : core::tr(L"Sorted descending");
            }
            header.invokable = true;
            header.focusable = true;
            columns_group.children.push_back(std::move(header));
        }
        if (!columns_group.children.empty()) {
            root.children.push_back(std::move(columns_group));
        }
        root.children.push_back(std::move(node));
    };
    add_pane_list(Pane::Primary);
    if (split_visible_) {
        add_pane_list(Pane::Secondary);
    }

    if (quick_look_.visible()) {
        AccessibilityNode preview =
            accessibility_item(L"quicklook", quick_look_.title(), UIA_PaneControlTypeId,
                               accessibility_bounds(quick_look_.bounds()));
        preview.help = quick_look_.subtitle();
        if (!quick_look_.detail().empty()) {
            if (!preview.help.empty()) {
                preview.help += L"\n";
            }
            preview.help += quick_look_.detail();
        }
        const int zoom = quick_look_.zoom_percent();
        if (zoom > 100) {
            if (!preview.help.empty()) {
                preview.help += L"  \u00B7  ";
            }
            preview.help += core::tr(L"Zoom {}%", { std::to_wstring(zoom) });
        }
        const int scroll = quick_look_.scroll_percent();
        if (scroll > 0) {
            if (!preview.help.empty()) {
                preview.help += L"  \u00B7  ";
            }
            preview.help += core::tr(L"Scrolled {}%", { std::to_wstring(scroll) });
        }
        preview.focusable = true;
        preview.focused = false;
        if (!quick_look_.text().empty()) {
            std::wstring text = quick_look_.text();
            constexpr std::size_t kMaxPreviewText = 8000;
            if (text.size() > kMaxPreviewText) {
                text.resize(kMaxPreviewText);
                text += L"\u2026";
            }
            AccessibilityNode body =
                accessibility_item(L"quicklook.text", std::move(text), UIA_TextControlTypeId,
                                   accessibility_bounds(quick_look_.bounds()));
            preview.children.push_back(std::move(body));
        }
        if (quick_look_.can_open()) {
            AccessibilityNode open =
                accessibility_item(L"quicklook.open", core::tr(L"Open"),
                                   UIA_ButtonControlTypeId,
                                   accessibility_bounds(quick_look_.open_rect()));
            open.invokable = true;
            open.focusable = true;
            preview.children.push_back(std::move(open));
        }
        AccessibilityNode close =
            accessibility_item(L"quicklook.close", core::tr(L"Close"), UIA_ButtonControlTypeId,
                               accessibility_bounds(quick_look_.close_rect()));
        close.invokable = true;
        close.focusable = true;
        preview.children.push_back(std::move(close));
        root.children.push_back(std::move(preview));
    }

    if (popup_.visible()) {
        AccessibilityNode menu = accessibility_item(
            L"menu",
            popup_.heading().empty() ? core::tr(L"Menu") : popup_.heading(),
            UIA_MenuControlTypeId, accessibility_bounds(popup_.bounds()));
        menu.focusable = true;
        for (const ui::PopupMenu::AccessibilityItem& row : popup_.accessibility_items()) {
            const std::wstring id = L"menu." + std::to_wstring(row.row);
            if (row.heading) {
                AccessibilityNode heading = accessibility_item(
                    id, row.label, UIA_TextControlTypeId, accessibility_bounds(row.rect));
                menu.children.push_back(std::move(heading));
                continue;
            }
            std::wstring label = row.label;
            AccessibilityNode item =
                accessibility_item(id, std::move(label), UIA_MenuItemControlTypeId,
                                   accessibility_bounds(row.rect));
            item.help = row.shortcut;
            item.enabled = row.enabled;
            item.invokable = true;
            item.focusable = true;
            item.toggleable = row.toggleable;
            item.toggled = row.checked;
            menu.children.push_back(std::move(item));
        }
        root.children.push_back(std::move(menu));
    }

    if (tooltip_visible_ && !tooltip_text_.empty()) {
        root.children.push_back(accessibility_item(
            L"tooltip", tooltip_text_, UIA_ToolTipControlTypeId,
            accessibility_bounds(tooltip_bounds())));
    }

    AccessibilityNode status = accessibility_item(
        L"status", ui::StatusBar::Describe(build_status_info()), UIA_TextControlTypeId,
        accessibility_bounds(status_bar_.bounds()));
    status.help = core::tr(L"Status");
    status.live_region = true;
    root.children.push_back(std::move(status));
    return root;
}

void MainWindow::notify_accessibility_structure(std::wstring_view id) {
    if (accessibility_ != nullptr) {
        accessibility_->NotifyStructureChanged(id);
    }
}

void MainWindow::notify_accessibility_name(std::wstring_view id, std::wstring name) {
    if (accessibility_ != nullptr) {
        accessibility_->NotifyNameChanged(id, std::move(name));
    }
}

void MainWindow::notify_accessibility_value(std::wstring_view id, std::wstring value) {
    if (accessibility_ != nullptr) {
        accessibility_->NotifyValueChanged(id, std::move(value));
    }
}

void MainWindow::notify_accessibility_live_region(std::wstring_view id) {
    if (accessibility_ != nullptr) {
        accessibility_->NotifyLiveRegionChanged(id);
    }
}

void MainWindow::notify_suggestion_selection() {
    if (accessibility_ == nullptr) {
        return;
    }
    std::vector<std::wstring> selected_ids;
    const std::vector<ui::Toolbar::AccessibilitySuggestion> suggestions =
        toolbar_.accessibility_suggestions();
    for (std::size_t index = 0; index < suggestions.size(); ++index) {
        if (suggestions[index].selected) {
            selected_ids.push_back(L"toolbar.suggestion." + std::to_wstring(index));
        }
    }
    accessibility_->NotifySelectionChanged(L"toolbar.suggestions",
                                           std::move(selected_ids), std::nullopt);
}

void MainWindow::invalidate_accessibility() {
    if (accessibility_ != nullptr) {
        accessibility_->Invalidate();
    }
}

void MainWindow::accessibility_action(const std::wstring& id,
                                      platform::AccessibilityAction action,
                                      const std::wstring& value) {
    if (action == platform::AccessibilityAction::Focus && window_ != nullptr) {
        SetForegroundWindow(window_);
        SetFocus(window_);
    }
    if (id == L"title.minimize") {
        if (action == platform::AccessibilityAction::Invoke) {
            ShowWindow(window_, SW_MINIMIZE);
        }
        return;
    }
    if (id == L"title.maximize") {
        if (action == platform::AccessibilityAction::Invoke) {
            ShowWindow(window_, IsZoomed(window_) != FALSE ? SW_RESTORE : SW_MAXIMIZE);
        }
        return;
    }
    if (id == L"title.close") {
        if (action == platform::AccessibilityAction::Invoke) {
            PostMessageW(window_, WM_CLOSE, 0, 0);
        }
        return;
    }
    if (id == L"tab.new") {
        if (action == platform::AccessibilityAction::Invoke) {
            create_new_tab();
        }
        return;
    }
    if (id == L"tab.scroll-left" || id == L"tab.scroll-right") {
        if (action == platform::AccessibilityAction::Invoke) {
            const bool changed =
                tab_strip_.ScrollPage(id == L"tab.scroll-left" ? -1 : 1);
            if (changed) {
                notify_accessibility_structure(L"tabs");
                invalidate_all();
            }
        }
        return;
    }
    if (id == L"tabs") {
        if (action == platform::AccessibilityAction::Focus ||
            action == platform::AccessibilityAction::Invoke) {
            set_focus_area(FocusArea::Tabs);
        }
        return;
    }
    if (id.starts_with(L"tab.")) {
        std::size_t index = 0;
        std::size_t consumed = 0;
        if (!parse_number(std::wstring_view(id).substr(4), index, consumed) ||
            consumed != id.size() - 4) {
            return;
        }
        if (index < tabs_.size()) {
            tab_strip_.SetKeyboardFocus(true);
            sidebar_.SetKeyboardFocus(false);
            activate_tab(index, true);
            focus_ = FocusArea::Tabs;
            notify_accessibility_focus();
            invalidate_all();
        }
        return;
    }
    if (id.starts_with(L"toolbar.suggestion.")) {
        std::size_t index = 0;
        std::size_t consumed = 0;
        constexpr std::size_t prefix_length = 19; // strlen("toolbar.suggestion.")
        if (!parse_number(std::wstring_view(id).substr(prefix_length), index, consumed) ||
            consumed != id.size() - prefix_length) {
            return;
        }
        if (action == platform::AccessibilityAction::Invoke) {
            toolbar_.ActivatePathSuggestion(index);
            invalidate_all();
        } else if (action == platform::AccessibilityAction::Select) {
            if (toolbar_.SelectPathSuggestion(index)) {
                notify_suggestion_selection();
                invalidate_all();
            }
        }
        return;
    }
    if (id == L"toolbar.path") {
        if (action == platform::AccessibilityAction::SetValue) {
            const std::wstring& current = path_for(focused_pane());
            if (!value.empty() &&
                CompareStringOrdinal(value.c_str(), static_cast<int>(value.size()),
                                     current.c_str(), static_cast<int>(current.size()),
                                     TRUE) != CSTR_EQUAL) {
                const std::wstring previous = current;
                navigate_to(value, true);
                if (!core::paths_equal(path_for(focused_pane()), previous)) {
                    // The value has navigated, so a live inline editor would
                    // only hold the old text. Close it and leave focus on the
                    // list instead of a field that is no longer editable.
                    toolbar_.CancelEditing();
                    if (focus_ == FocusArea::Path) {
                        set_focus_area(FocusArea::List);
                    }
                }
            }
        } else if (action == platform::AccessibilityAction::Focus ||
                   action == platform::AccessibilityAction::Invoke) {
            toolbar_.FocusPathForEditing();
            set_focus_area(FocusArea::Path);
        }
        return;
    }
    if (id == L"toolbar.filter") {
        if (action == platform::AccessibilityAction::SetValue) {
            apply_filter(focused_pane(), value);
        } else if (action == platform::AccessibilityAction::Focus ||
                   action == platform::AccessibilityAction::Invoke) {
            toolbar_.FocusFilter();
            set_focus_area(FocusArea::Path);
        }
        return;
    }
    if (id == L"toolbar.clear-filter") {
        if (action == platform::AccessibilityAction::Invoke) {
            toolbar_.ClearFilter();
        }
        return;
    }
    if (id == L"quicklook.close") {
        if (action == platform::AccessibilityAction::Invoke) {
            close_quick_look();
        }
        return;
    }
    if (id == L"quicklook.open") {
        if (action == platform::AccessibilityAction::Invoke) {
            activate_quick_look();
        }
        return;
    }
    if (id.starts_with(L"menu.")) {
        std::size_t row = 0;
        std::size_t consumed = 0;
        if ((action != platform::AccessibilityAction::Invoke &&
             action != platform::AccessibilityAction::Toggle) ||
            !parse_number(std::wstring_view(id).substr(5), row, consumed) ||
            consumed != id.size() - 5) {
            return;
        }
        if (popup_.activate_item(row)) {
            sync_popup_accessibility();
        }
        return;
    }
    if (id.starts_with(L"toolbar.")) {
        const std::wstring command = id.substr(8);
        if (action != platform::AccessibilityAction::Invoke) {
            return;
        }
        if (command == L"back") {
            go_back(focused_pane());
        } else if (command == L"forward") {
            go_forward(focused_pane());
        } else if (command == L"up") {
            go_up(focused_pane());
        } else if (command == L"refresh") {
            refresh();
        } else if (command == L"split") {
            toggle_split();
        } else if (command == L"crumbs") {
            show_hidden_crumbs_menu(toolbar_.overflow_rect());
        } else if (command == L"settings") {
            show_settings_menu();
        }
        return;
    }
    if (id == L"sidebar") {
        if (action == platform::AccessibilityAction::Focus ||
            action == platform::AccessibilityAction::Invoke) {
            set_focus_area(FocusArea::Sidebar);
        }
        return;
    }
    if (id.starts_with(L"sidebar.")) {
        std::size_t index = 0;
        std::size_t consumed = 0;
        if (!parse_number(std::wstring_view(id).substr(8), index, consumed) ||
            consumed != id.size() - 8) {
            return;
        }
        const std::vector<ui::SidebarItem>& places = sidebar_.items();
        if (index < places.size()) {
            const std::wstring path = places[index].path;
            if (action == platform::AccessibilityAction::Focus ||
                action == platform::AccessibilityAction::Select) {
                set_focus_area(FocusArea::Sidebar);
                sidebar_.FocusItem(index);
                notify_accessibility_focus();
                invalidate_all();
            } else if (action == platform::AccessibilityAction::Invoke) {
                set_focus_area(FocusArea::Sidebar);
                sidebar_.FocusItem(index);
                navigate_to(path, true);
                notify_accessibility_focus();
            }
        }
        return;
    }
    if (id == L"rename.editor") {
        ui::FileListView& list = list_for(focused_pane());
        if (action == platform::AccessibilityAction::SetValue) {
            list.SetRenameText(value);
            notify_accessibility_value(L"rename.editor", list.rename_text());
            invalidate_all();
        } else if (action == platform::AccessibilityAction::Focus ||
                   action == platform::AccessibilityAction::Invoke) {
            set_focus_area(FocusArea::List);
        }
        return;
    }
    if (id == L"pane.primary.header" || id == L"pane.secondary.header") {
        if (action == platform::AccessibilityAction::Invoke ||
            action == platform::AccessibilityAction::Focus) {
            set_focused_pane(id == L"pane.primary.header" ? Pane::Primary : Pane::Secondary);
            ensure_list_keyboard_selection();
            set_focus_area(FocusArea::List);
        }
        return;
    }
    if (id == L"pane.primary.list" || id == L"pane.secondary.list") {
        const Pane pane =
            id == L"pane.primary.list" ? Pane::Primary : Pane::Secondary;
        ui::FileListView& list = list_for(pane);
        if (action == platform::AccessibilityAction::Scroll) {
            bool changed = false;
            if (value == L"small-increment") {
                changed = list.ScrollByRows(1);
            } else if (value == L"small-decrement") {
                changed = list.ScrollByRows(-1);
            } else if (value == L"large-increment") {
                changed = list.ScrollByPages(1.0f);
            } else if (value == L"large-decrement") {
                changed = list.ScrollByPages(-1.0f);
            }
            if (changed) {
                if (accessibility_ != nullptr) {
                    accessibility_->Invalidate();
                }
                invalidate_all();
            }
            return;
        }
        if (action == platform::AccessibilityAction::SetScrollPercent) {
            std::size_t hundredths = 0;
            std::size_t consumed = 0;
            if (parse_number(value, hundredths, consumed) && consumed == value.size() &&
                list.ScrollToFraction(static_cast<float>(hundredths) / 10000.0f)) {
                if (accessibility_ != nullptr) {
                    accessibility_->Invalidate();
                }
                invalidate_all();
            }
            return;
        }
        if (action == platform::AccessibilityAction::Focus ||
            action == platform::AccessibilityAction::Invoke) {
            set_focused_pane(pane);
            if (!list.has_selection() && list.row_count() > 0) {
                std::size_t row = list.focused_row().value_or(0);
                if (row >= list.row_count()) {
                    row = 0;
                }
                list.select_row(row, false, false);
            }
            set_focus_area(FocusArea::List);
        }
        return;
    }
    if (id.starts_with(L"pane.primary.column.") ||
        id.starts_with(L"pane.secondary.column.")) {
        const bool secondary = id.starts_with(L"pane.secondary.column.");
        const std::wstring_view prefix =
            secondary ? std::wstring_view(L"pane.secondary.column.")
                      : std::wstring_view(L"pane.primary.column.");
        std::size_t column = 0;
        std::size_t consumed = 0;
        const std::wstring_view tail(id);
        if (action == platform::AccessibilityAction::Invoke &&
            parse_number(tail.substr(prefix.size()), column, consumed) &&
            consumed == tail.size() - prefix.size()) {
            const Pane pane = secondary ? Pane::Secondary : Pane::Primary;
            set_focused_pane(pane);
            sort_by(pane, list_for(pane).column_sort_key(column));
            notify_accessibility_structure(
                secondary ? L"pane.secondary.list" : L"pane.primary.list");
            invalidate_all();
        }
        return;
    }

    const auto entry_action = [&](Pane pane) {
        const std::wstring prefix =
            pane == Pane::Primary ? L"pane.primary.entry." : L"pane.secondary.entry.";
        if (!id.starts_with(prefix)) {
            return false;
        }
        std::wstring_view tail(id);
        tail.remove_prefix(prefix.size());
        std::size_t row = 0;
        std::size_t consumed = 0;
        if (!parse_number(tail, row, consumed) || consumed >= tail.size() ||
            tail[consumed] != L'.') {
            return true;
        }
        std::size_t hash = 0;
        std::size_t hash_consumed = 0;
        if (!parse_number(tail.substr(consumed + 1), hash, hash_consumed) ||
            consumed + 1 + hash_consumed != tail.size()) {
            return true;
        }

        ui::FileListView& list = list_for(pane);
        const core::FileEntry* entry = list.row_entry(row);
        if (entry == nullptr || stable_name_hash(entry->name) != hash) {
            return true;
        }

        if (action == platform::AccessibilityAction::ScrollIntoView) {
            if (list.ScrollRowIntoView(row)) {
                if (accessibility_ != nullptr) {
                    accessibility_->Invalidate();
                }
                invalidate_all();
            }
            return true;
        }

        set_focused_pane(pane);
        set_focus_area(FocusArea::List);
        if (action == platform::AccessibilityAction::Invoke) {
            list.select_row(row, false, false);
            list.activate_row(row);
        } else if (action == platform::AccessibilityAction::Select) {
            list.select_row(row, false, false);
        } else if (action == platform::AccessibilityAction::Focus) {
            list.focus_row(row);
        } else if (action == platform::AccessibilityAction::AddToSelection) {
            list.select_row(row, true, false);
        } else if (action == platform::AccessibilityAction::RemoveFromSelection) {
            list.select_row(row, false, true);
        }
        notify_accessibility_focus();
        invalidate_all();
        return true;
    };
    if (entry_action(Pane::Primary) || entry_action(Pane::Secondary)) {
        return;
    }
}

std::wstring MainWindow::drop_target_at(POINT screen) {
    const int previous_tab = drop_tab_index_;
    drop_tab_index_ = -1;
    drop_folder_path_.clear();
    if (window_ == nullptr || current_path_.empty()) {
        if (previous_tab != -1) {
            tab_strip_.SetDropIndex(-1);
            invalidate_all();
        }
        return {};
    }

    POINT client = screen;
    if (ScreenToClient(window_, &client) == FALSE) {
        return {};
    }
    const float scale = dip_scale();
    const D2D1_POINT_2F point = D2D1::Point2F(static_cast<float>(client.x) / scale,
                                              static_cast<float>(client.y) / scale);

    std::wstring target;
    std::wstring folder_candidate;
    Pane folder_pane = Pane::Primary;
    if (ui::contains(tab_strip_.bounds(), point.x, point.y)) {
        const int index = tab_strip_.TabIndexAt(point.x, point.y);
        if (index >= 0 && static_cast<std::size_t>(index) < tabs_.size()) {
            const std::size_t tab_index = static_cast<std::size_t>(index);
            drop_tab_index_ = index;
            target = tab_index == active_tab_ ? current_path_ : tabs_[tab_index].path;
        }
    } else if (ui::contains(sidebar_.bounds(), point.x, point.y)) {
        target = sidebar_.PathAt(point.x, point.y);
    } else if (ui::contains(file_list_.bounds(), point.x, point.y)) {
        target = file_list_.DropDestinationAt(point.x, point.y);
        const core::FileEntry* entry = file_list_.EntryAt(point.x, point.y);
        if (entry != nullptr && entry->is_directory) {
            folder_candidate = target;
            folder_pane = Pane::Primary;
        }
    } else if (split_visible_ && ui::contains(secondary_list_.bounds(), point.x, point.y)) {
        target = secondary_list_.DropDestinationAt(point.x, point.y);
        const core::FileEntry* entry = secondary_list_.EntryAt(point.x, point.y);
        if (entry != nullptr && entry->is_directory) {
            folder_candidate = target;
            folder_pane = Pane::Secondary;
        }
    }
    if (drop_tab_index_ != previous_tab) {
        tab_strip_.SetDropIndex(drop_tab_index_);
        invalidate_all();
    }
    drop_folder_path_ = folder_candidate;
    drop_folder_pane_ = folder_pane;
    return target;
}

void MainWindow::on_drop_hover(const std::wstring& destination) {
    if (destination == drop_destination_) {
        return;
    }
    drop_destination_ = destination;
    tab_strip_.SetDropIndex(drop_tab_index_);
    sidebar_.SetDropPath(drop_destination_);
    file_list_.SetDropDestination(drop_destination_);
    secondary_list_.SetDropDestination(drop_destination_);
    if (window_ != nullptr) {
        KillTimer(window_, kSpringOpenTimerId);
    }
    spring_open_path_.clear();
    if (!destination.empty() && destination == drop_folder_path_) {
        spring_open_path_ = destination;
        spring_open_pane_ = drop_folder_pane_;
        SetTimer(window_, kSpringOpenTimerId, kSpringOpenDelayMs, nullptr);
    }
    invalidate_all();
}

void MainWindow::on_files_dropped(std::vector<std::wstring> sources,
                                  const std::wstring& destination, bool move) {
    const int dropped_tab = drop_tab_index_;
    drop_tab_index_ = -1;
    drop_destination_.clear();
    drop_folder_path_.clear();
    spring_open_path_.clear();
    KillTimer(window_, kSpringOpenTimerId);
    tab_strip_.SetDropIndex(-1);
    sidebar_.SetDropPath({});
    file_list_.SetDropDestination({});
    secondary_list_.SetDropDestination({});
    invalidate_all();

    const bool in_archive = platform::locate_archive(destination).valid();
    // A copy dropped back into the item's own folder is valid; the shell
    // generates an Explorer-style "- Copy" name. A same-folder move is a
    // no-op and stays filtered out.
    const std::vector<std::wstring> accepted =
        core::filter_drop_sources(sources, destination, !move);
    if (accepted.empty()) {
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    bool started = false;
    if (in_archive) {
        started =
            platform::paste_into_archive(window_, destination, accepted, operation_id, error);
    } else {
        started = move ? platform::move_items(window_, accepted, destination, operation_id, error)
                       : platform::copy_items(window_, accepted, destination, operation_id, error);
    }
    if (!started) {
        platform::show_operation_error(
            window_,
            in_archive
                ? core::tr(L"The items could not be copied into the archive.")
                : move ? core::tr(L"The items could not be moved.")
                       : core::tr(L"The items could not be copied."),
            error);
        return;
    }

    const bool copied = in_archive || !move;
    rename_history_.Clear();
    active_operations_[operation_id] =
        copied ? core::count_message(accepted.size(), L"1 item copied.", L"{} items copied.")
               : core::count_message(accepted.size(), L"1 item moved.", L"{} items moved.");
    if (dropped_tab >= 0 && static_cast<std::size_t>(dropped_tab) < tabs_.size() &&
        static_cast<std::size_t>(dropped_tab) != active_tab_) {
        activate_tab(static_cast<std::size_t>(dropped_tab), true);
    }
    show_status_message(
        copied ? core::count_message(accepted.size(), L"Copying 1 item…", L"Copying {} items…")
               : core::count_message(accepted.size(), L"Moving 1 item…", L"Moving {} items…"));
}

void MainWindow::start_drag_from_list() {
    hide_tooltip();
    drag_pending_ = false;
    if (drag_paths_.empty()) {
        return;
    }

    const bool in_archive = platform::locate_archive(path_for(focused_pane())).valid();
    std::vector<std::wstring> paths;
    std::wstring cleanup_directory;
    if (in_archive) {
        std::wstring error;
        cleanup_directory =
            platform::extract_archive_items_for_drag(window_, drag_paths_, error);
        drag_paths_.clear();
        if (cleanup_directory.empty()) {
            platform::show_operation_error(
                window_, core::tr(L"The items could not be prepared for dragging."), error);
            invalidate_all();
            return;
        }

        std::error_code code;
        for (std::filesystem::directory_iterator it(cleanup_directory, code), end;
             !code && it != end; it.increment(code)) {
            paths.push_back(it->path().wstring());
        }
        if (paths.empty()) {
            std::filesystem::remove_all(cleanup_directory, code);
            show_status_message(core::tr(L"The items could not be prepared for dragging."));
            invalidate_all();
            return;
        }
    } else {
        paths = std::move(drag_paths_);
        drag_paths_.clear();
    }

    const DWORD allowed = in_archive ? DROPEFFECT_COPY : (DROPEFFECT_COPY | DROPEFFECT_MOVE);
    const DWORD effect = platform::drag_files(window_, paths, allowed);
    if (effect == DROPEFFECT_NONE) {
        std::error_code code;
        std::filesystem::remove_all(cleanup_directory, code);
    } else if (!cleanup_directory.empty()) {
        platform::schedule_directory_removal(std::move(cleanup_directory));
    }
    if (!in_archive && (effect & DROPEFFECT_MOVE) != 0) {
        SetTimer(window_, kDropRefreshTimerId, kDropRefreshDelayMs, nullptr);
    }
    invalidate_all();
}

void MainWindow::cancel_drag_candidate() {
    drag_pending_ = false;
    drag_paths_.clear();
}

void MainWindow::initialize_sidebar() {
    std::vector<ui::SidebarItem> items;
    items.reserve(places_.size() + drives_.size());

    for (const platform::UserPlace& place : places_) {
        ui::SidebarItem item;
        item.label = place.label;
        item.path = place.path;
        item.icon = icon_for_place(place.id);
        items.push_back(std::move(item));
    }

    for (const std::wstring& favorite : settings_.favorites) {
        ui::SidebarItem item;
        item.path = favorite;
        item.label = tab_title(favorite);
        item.icon = ui::Icon::Star;
        item.is_favorite = true;
        items.push_back(std::move(item));
    }

    for (const platform::DriveInfo& drive : drives_) {
        ui::SidebarItem item;
        item.label = drive.display_name;
        item.path = drive.root;
        item.icon = ui::Icon::Drive;
        item.is_drive = true;
        item.free_bytes = drive.free_bytes;
        item.total_bytes = drive.total_bytes;
        items.push_back(std::move(item));
    }

    ui::SidebarItem network;
    network.label = core::tr(L"Network");
    network.path = kNetworkRootPath;
    network.icon = ui::Icon::Network;
    network.is_network = true;
    items.push_back(std::move(network));

    for (const platform::NetworkServer& server : network_servers_) {
        ui::SidebarItem item;
        item.label = server.display_name;
        item.path = server.remote_name;
        item.icon = ui::Icon::Network;
        item.is_network = true;
        items.push_back(std::move(item));
    }

    sidebar_.SetItems(std::move(items), current_path_);
    notify_accessibility_structure(L"sidebar");
}

std::wstring MainWindow::resolve_initial_path() const {
    if (!initial_path_.empty()) {
        const std::wstring path = resolve_openable_folder(initial_path_);
        if (!path.empty()) {
            return path;
        }
    }
    if (!settings_.last_path.empty()) {
        const std::wstring path = resolve_openable_folder(settings_.last_path);
        if (!path.empty()) {
            return path;
        }
    }
    for (const platform::UserPlace& place : places_) {
        if (place.id == L"home" && !place.path.empty()) {
            return place.path;
        }
    }
    return L"C:\\";
}

MainWindow::Pane MainWindow::focused_pane() const {
    return split_visible_ ? active_pane_ : Pane::Primary;
}

ui::FileListView& MainWindow::list_for(Pane pane) {
    return pane == Pane::Secondary ? secondary_list_ : file_list_;
}

const ui::FileListView& MainWindow::list_for(Pane pane) const {
    return pane == Pane::Secondary ? secondary_list_ : file_list_;
}

std::wstring& MainWindow::path_for(Pane pane) {
    return pane == Pane::Secondary ? secondary_path_ : current_path_;
}

const std::wstring& MainWindow::path_for(Pane pane) const {
    return pane == Pane::Secondary ? secondary_path_ : current_path_;
}

core::NavigationHistory& MainWindow::history_for(Pane pane) {
    return pane == Pane::Secondary ? secondary_history_ : history_;
}

bool MainWindow::loading_for(Pane pane) const {
    return pane == Pane::Secondary ? secondary_loading_ : loading_;
}

bool MainWindow::pane_in_archive(Pane pane) const {
    return platform::locate_archive(path_for(pane)).valid();
}

bool MainWindow::search_active_for(Pane pane) const {
    return pane == Pane::Primary && !tabs_.empty() && tabs_[active_tab_].search_active;
}

void MainWindow::set_focused_pane(Pane pane) {
    if (!split_visible_) {
        pane = Pane::Primary;
    }
    if (active_pane_ == pane) {
        return;
    }
    active_pane_ = pane;
    sidebar_.SetCurrentPath(path_for(pane));
    if (focus_ == FocusArea::Sidebar) {
        sidebar_.FocusCurrent();
    }
    update_toolbar();
    notify_accessibility_focus();
    invalidate_all();
}

void MainWindow::layout() {
    if (window_ == nullptr) {
        return;
    }
    const float width = renderer_.width();
    const float height = renderer_.height();
    if (width <= 1.0f || height <= 1.0f) {
        return;
    }

    title_bar_.Layout(D2D1::RectF(0.0f, 0.0f, width, ui::kTitleBarHeight));
    tab_strip_.Layout(D2D1::RectF(
        ui::kTitleBarTabsLeft, 0.0f,
        std::max(ui::kTitleBarTabsLeft + 80.0f, width - ui::kTitleBarControlsWidth),
        ui::kTitleBarHeight));
    toolbar_.Layout(renderer_,
                    D2D1::RectF(0.0f, ui::kTitleBarHeight, width,
                                ui::kTitleBarHeight + ui::kToolbarHeight));

    const float content_top = ui::kTitleBarHeight + ui::kToolbarHeight;
    const float content_bottom = std::max(content_top, height - ui::kStatusBarHeight);
    float sidebar_width = 0.0f;
    if (sidebar_visible_) {
        const float automatic_width =
            std::min(ui::kSidebarWidth, std::max(kSidebarMinWidth, width * 0.30f));
        const float maximum_width = std::max(
            kSidebarMinWidth, std::min(kSidebarMaxWidth, width * 0.45f));
        const float preferred_width =
            sidebar_width_dip_ > 0 ? static_cast<float>(sidebar_width_dip_) : automatic_width;
        sidebar_width = std::clamp(preferred_width, kSidebarMinWidth, maximum_width);
    }
    sidebar_divider_rect_ =
        sidebar_visible_
            ? D2D1::RectF(sidebar_width - 4.0f, content_top, sidebar_width + 4.0f,
                          content_bottom)
            : D2D1::RectF();
    sidebar_.Layout(D2D1::RectF(0.0f, content_top, sidebar_width, content_bottom));

    if (split_visible_) {
        const float content_width = std::max(1.0f, width - sidebar_width);
        const float min_side =
            std::min(kPaneMinWidth, std::max(140.0f, content_width * 0.5f - kPaneGutter));
        const float split_x =
            std::clamp(sidebar_width + content_width * split_ratio_,
                       sidebar_width + min_side, width - min_side);
        const float left_edge = split_x - kPaneGutter * 0.5f;
        const float right_edge = split_x + kPaneGutter * 0.5f;

        primary_pane_bar_ =
            D2D1::RectF(sidebar_width, content_top, left_edge, content_top + kPaneHeaderHeight);
        secondary_pane_bar_ =
            D2D1::RectF(right_edge, content_top, width, content_top + kPaneHeaderHeight);
        split_divider_rect_ =
            D2D1::RectF(split_x - 5.0f, content_top, split_x + 5.0f, content_bottom);

        file_list_.Layout(D2D1::RectF(sidebar_width, content_top + kPaneHeaderHeight,
                                      left_edge, content_bottom));
        secondary_list_.Layout(D2D1::RectF(right_edge, content_top + kPaneHeaderHeight,
                                           width, content_bottom));
    } else {
        primary_pane_bar_ = {};
        secondary_pane_bar_ = {};
        split_divider_rect_ = {};
        file_list_.Layout(D2D1::RectF(sidebar_width, content_top, width, content_bottom));
        secondary_list_.Layout(D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f));
    }

    status_bar_.Layout(
        D2D1::RectF(0.0f, height - ui::kStatusBarHeight, width, height));
    quick_look_.Layout(D2D1::RectF(0.0f, content_top, width, content_bottom));

    if (popup_.visible()) {
        popup_.Hide();
        sync_popup_accessibility();
    }
    notify_accessibility_structure(L"root");
}

void MainWindow::paint_pane_header(Pane pane) {
    ID2D1HwndRenderTarget* target = renderer_.target();
    if (target == nullptr) {
        return;
    }
    const D2D1_RECT_F bar =
        pane == Pane::Primary ? primary_pane_bar_ : secondary_pane_bar_;
    if (bar.right <= bar.left) {
        return;
    }

    const bool active = active_pane_ == pane;
    if (ID2D1SolidColorBrush* brush =
            renderer_.brush(active ? theme_.raised : theme_.content)) {
        target->FillRectangle(bar, brush);
    }
    if (ID2D1SolidColorBrush* border = renderer_.brush(theme_.border)) {
        target->DrawLine(D2D1::Point2F(bar.left, bar.bottom - 0.5f),
                         D2D1::Point2F(bar.right, bar.bottom - 0.5f), border, 1.0f);
    }
    if (active) {
        if (ID2D1SolidColorBrush* accent = renderer_.brush(theme_.accent)) {
            target->FillRectangle(D2D1::RectF(bar.left + 14.0f, bar.bottom - 2.5f,
                                              bar.left + 46.0f, bar.bottom - 0.5f),
                                  accent);
        }
    }

    const D2D1_RECT_F icon_rect = D2D1::RectF(
        bar.left + 14.0f, bar.top + (kPaneHeaderHeight - 14.0f) * 0.5f,
        bar.left + 28.0f, bar.top + (kPaneHeaderHeight + 14.0f) * 0.5f);
    draw_icon(renderer_, ui::Icon::Folder, icon_rect,
              active ? theme_.accent : theme_.text_muted, 1.2f);

    const std::wstring path = path_for(pane);
    const std::wstring title = tab_title(path);
    const float title_x = icon_rect.right + 8.0f;
    const float title_width =
        renderer_.measure_text(title, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const float title_right = std::min(bar.right - 12.0f, title_x + title_width + 2.0f);
    renderer_.draw_text(title, D2D1::RectF(title_x, bar.top, title_right, bar.bottom), 12.0f,
                        DWRITE_FONT_WEIGHT_SEMI_BOLD,
                        active ? theme_.text : theme_.text_secondary);

    const float path_x = title_right + 10.0f;
    if (path_x < bar.right - 24.0f) {
        renderer_.draw_text(path, D2D1::RectF(path_x, bar.top, bar.right - 12.0f, bar.bottom),
                            11.0f, DWRITE_FONT_WEIGHT_NORMAL, theme_.text_muted);
    }
}

void MainWindow::paint() {
    if (painting_) {
        return;
    }
    painting_ = true;
    if (!renderer_.Begin(theme_.window)) {
        painting_ = false;
        invalidate_all();
        return;
    }

    title_bar_.Paint(renderer_, theme_, IsZoomed(window_) != FALSE, active_);
    tab_strip_.Paint(renderer_, theme_);
    toolbar_.Paint(renderer_, theme_);
    sidebar_.Paint(renderer_, theme_);
    if (sidebar_visible_ && (sidebar_dragging_ || sidebar_hovered_)) {
        if (ID2D1SolidColorBrush* divider = renderer_.brush(theme_.border_strong)) {
            const float x = sidebar_.bounds().right - 1.0f;
            renderer_.target()->DrawLine(
                D2D1::Point2F(x, sidebar_.bounds().top),
                D2D1::Point2F(x, sidebar_.bounds().bottom), divider, 2.0f);
        }
    }
    if (split_visible_) {
        paint_pane_header(Pane::Primary);
        paint_pane_header(Pane::Secondary);
        if (ID2D1SolidColorBrush* divider = renderer_.brush(
                split_dragging_ || split_hovered_ ? theme_.border_strong : theme_.border)) {
            const float x = (split_divider_rect_.left + split_divider_rect_.right) * 0.5f;
            renderer_.target()->DrawLine(
                D2D1::Point2F(x, split_divider_rect_.top),
                D2D1::Point2F(x, split_divider_rect_.bottom), divider, 1.0f);
        }
    }
    file_list_.Paint(renderer_, theme_);
    if (split_visible_) {
        secondary_list_.Paint(renderer_, theme_);
    }
    status_bar_.Paint(renderer_, theme_, build_status_info());
    quick_look_.Paint(renderer_, theme_);
    toolbar_.PaintPathSuggestions(renderer_, theme_);
    popup_.Paint(renderer_, theme_);
    paint_tooltip();

    if (!renderer_.End()) {
        invalidate_all();
    }
    painting_ = false;
}

ui::StatusInfo MainWindow::build_status_info() const {
    ui::StatusInfo info;
    const Pane pane = focused_pane();
    const ui::FileListView& list = list_for(pane);
    if (const core::DirectoryListing* listing = list.listing()) {
        info.item_count = listing->size();
        info.folder_count = listing->folder_count;
        info.file_count = listing->file_count;
    }
    info.selected_count = list.selected_count();
    info.selected_bytes = list.selected_bytes();
    info.selection_includes_folders = list.selected_includes_folders();
    if (pane == Pane::Secondary) {
        info.free_bytes = secondary_free_bytes_;
        info.total_bytes = secondary_total_bytes_;
        info.has_free_space = secondary_has_free_space_;
    } else {
        info.free_bytes = free_bytes_;
        info.total_bytes = total_bytes_;
        info.has_free_space = has_free_space_;
    }
    info.working_set_bytes = metrics_.working_set_bytes();
    info.cpu_percent = metrics_.cpu_percent();
    info.loading = loading_for(pane);
    info.message = status_message_;
    if (info.message.empty() && pane == Pane::Primary && !tabs_.empty() &&
        tabs_[active_tab_].search_active && !tabs_[active_tab_].search_query.empty()) {
        const TabState& tab = tabs_[active_tab_];
        if (tab.search_running) {
            info.message = core::tr(L"Searching subfolders\u2026");
        } else if (info.item_count == 1) {
            info.message =
                core::tr(L"1 result for \"{}\"", { tab.search_query });
        } else {
            info.message = core::tr(L"{} results for \"{}\"",
                                    { std::to_wstring(info.item_count), tab.search_query });
        }
    }
    if (info.message.empty() && !list.filter().empty()) {
        const std::size_t total = list.listing() ? list.listing()->size() : 0;
        const std::size_t shown = list.visible_count();
        info.message =
            total == 1
                ? core::tr(L"Filtered: {} of 1 item", { std::to_wstring(shown) })
                : core::tr(L"Filtered: {} of {} items",
                           { std::to_wstring(shown), std::to_wstring(total) });
    }
    return info;
}

void MainWindow::update_toolbar() {
    const Pane pane = focused_pane();
    ui::ToolbarState state;
    state.can_back = history_for(pane).CanGoBack();
    state.can_forward = history_for(pane).CanGoForward();
    state.can_up = !path_for(pane).empty() && !core::is_root_path(path_for(pane));
    state.loading = loading_for(pane);
    state.split = split_visible_;
    state.path = path_for(pane);
    const bool searching =
        pane == Pane::Primary && !tabs_.empty() && tabs_[active_tab_].search_active;
    state.search_scope = searching;
    state.search_archive =
        searching && platform::locate_archive(current_path_).valid();
    state.filter = searching ? tabs_[active_tab_].search_query
                             : std::wstring(list_for(pane).filter());
    toolbar_.SetState(std::move(state));
    if (initialized_) {
        toolbar_.RefreshLayout(renderer_);
    }
    const bool filter_visible = toolbar_.HasActiveFilter() || toolbar_.IsFiltering();
    const bool overflow_visible = !toolbar_.overflow_crumbs().empty();
    if (filter_visible != accessibility_filter_visible_ ||
        overflow_visible != accessibility_overflow_visible_) {
        accessibility_filter_visible_ = filter_visible;
        accessibility_overflow_visible_ = overflow_visible;
        notify_accessibility_structure(L"toolbar");
    }
    if (accessibility_ != nullptr) {
        notify_accessibility_value(L"toolbar.path", toolbar_.path_text());
        notify_accessibility_value(L"toolbar.filter", toolbar_.filter_text());
        const std::wstring& current = path_for(focused_pane());
        const std::vector<ui::SidebarItem>& places = sidebar_.items();
        std::vector<std::wstring> selected;
        for (std::size_t index = 0; index < places.size(); ++index) {
            if (core::paths_equal(places[index].path, current)) {
                selected.push_back(L"sidebar." + std::to_wstring(index));
                break;
            }
        }
        accessibility_->NotifySelectionChanged(L"sidebar", std::move(selected), std::nullopt);
    }
}

void MainWindow::update_window_title() {
    std::wstring title = L"Unforgettable";
    if (!current_path_.empty()) {
        const std::wstring name = core::file_name(current_path_);
        if (!name.empty()) {
            title = name + L" \u2014 Unforgettable";
        }
    }
    SetWindowTextW(window_, title.c_str());
    notify_accessibility_name(L"root", title);
}

void MainWindow::show_system_menu(int screen_x, int screen_y) {
    HMENU menu = GetSystemMenu(window_, FALSE);
    if (menu == nullptr) {
        return;
    }
    // TrackPopupMenu is called directly, so the item states that
    // DefWindowProc would normally refresh for us are set here.
    const bool maximized = IsZoomed(window_) != FALSE;
    EnableMenuItem(menu, SC_RESTORE, MF_BYCOMMAND | (maximized ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, SC_MOVE, MF_BYCOMMAND | (maximized ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, SC_SIZE, MF_BYCOMMAND | (maximized ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, SC_MAXIMIZE, MF_BYCOMMAND | (maximized ? MF_GRAYED : MF_ENABLED));

    SetForegroundWindow(window_);
    const UINT command =
        TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, screen_x, screen_y,
                       0, window_, nullptr);
    if (command != 0) {
        PostMessageW(window_, WM_SYSCOMMAND, command, 0);
    }
}

bool MainWindow::use_light_theme() const {
    switch (settings_.theme) {
    case core::ThemeMode::Light:
        return true;
    case core::ThemeMode::Dark:
        return false;
    case core::ThemeMode::System:
        return platform::system_uses_light_theme();
    }
    return false;
}

void MainWindow::apply_theme() {
    theme_ = ui::make_theme(use_light_theme(), platform::system_uses_high_contrast());
    if (window_ != nullptr) {
        const BOOL dark = theme_.dark ? TRUE : FALSE;
        DwmSetWindowAttribute(window_, kDwmUseImmersiveDarkMode, &dark, sizeof(dark));
        const int preference = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(window_, kDwmWindowCornerPreference, &preference,
                              sizeof(preference));
    }
    if (initialized_) {
        toolbar_.RefreshLayout(renderer_);
    }
    invalidate_all();
}

void MainWindow::navigate_to(std::wstring path, bool add_history) {
    // Any navigation ends an active address or filter edit. Committed editors
    // clear this flag first, but breadcrumbs, hidden segments, sidebar places
    // and automation actions can navigate while the editor is still open.
    if (toolbar_.IsEditing()) {
        toolbar_.CancelEditing();
        if (focus_ == FocusArea::Path) {
            set_focus_area(FocusArea::List);
        }
    }
    if (focused_pane() == Pane::Secondary) {
        navigate_secondary_to(std::move(path), add_history);
    } else {
        navigate_primary_to(std::move(path), add_history);
    }
}

void MainWindow::navigate_primary_to(std::wstring path, bool add_history) {
    close_quick_look();
    std::wstring normalized = core::normalize_path(path, current_path_);
    if (normalized.empty()) {
        show_status_message(core::tr(L"That path is not valid."));
        return;
    }
    if (!tabs_.empty()) {
        end_search(false);
    }

    const bool same = !current_path_.empty() && core::paths_equal(current_path_, normalized);
    if (same) {
        refresh_pane(Pane::Primary);
        return;
    }

    pending_select_name_.clear();
    pending_rename_name_.clear();

    if (add_history) {
        history_.Push(normalized);
    } else if (history_.EntryCount() == 0) {
        history_.Reset(normalized);
    }

    current_path_ = std::move(normalized);
    status_message_.clear();
    if (!file_list_.filter().empty()) {
        file_list_.SetFilter({});
    }
    apply_folder_view(file_list_, current_path_);
    sidebar_.SetCurrentPath(path_for(focused_pane()));
    update_window_title();
    update_tab_strip();
    update_toolbar();
    start_load(false);
}

void MainWindow::navigate_secondary_to(std::wstring path, bool add_history) {
    if (!split_visible_) {
        return;
    }
    close_quick_look();
    std::wstring normalized = core::normalize_path(path, secondary_path_);
    if (normalized.empty()) {
        show_status_message(core::tr(L"That path is not valid."));
        return;
    }

    const bool same =
        !secondary_path_.empty() && core::paths_equal(secondary_path_, normalized);
    if (same) {
        start_load_secondary(true);
        return;
    }

    secondary_pending_select_name_.clear();
    secondary_pending_rename_name_.clear();

    if (add_history) {
        secondary_history_.Push(normalized);
    } else if (secondary_history_.EntryCount() == 0) {
        secondary_history_.Reset(normalized);
    }

    secondary_path_ = std::move(normalized);
    status_message_.clear();
    if (!secondary_list_.filter().empty()) {
        secondary_list_.SetFilter({});
    }
    apply_folder_view(secondary_list_, secondary_path_);
    if (focused_pane() == Pane::Secondary) {
        sidebar_.SetCurrentPath(secondary_path_);
        update_toolbar();
    }
    start_load_secondary(false);
}

void MainWindow::toggle_split() {
    set_split_visible(!split_visible_, true, true);
}

void MainWindow::set_split_visible(bool visible, bool announce, bool persist) {
    close_quick_look();
    split_visible_ = visible;
    if (split_visible_) {
        if (secondary_path_.empty()) {
            secondary_path_ = current_path_;
            secondary_history_.Reset(secondary_path_);
            apply_folder_view(secondary_list_, secondary_path_);
        }
        if (!secondary_loader_) {
            secondary_loader_ =
                std::make_unique<services::DirectoryLoader>(window_, kDirectoryMessage);
        }
        if (secondary_watcher_) {
            secondary_watcher_->Watch(secondary_path_);
        }
        active_pane_ = Pane::Primary;
        layout();
        const bool same = secondary_list_.listing() != nullptr &&
                          core::paths_equal(secondary_list_.listing()->path, secondary_path_);
        start_load_secondary(same);
        if (announce) {
            show_status_message(core::tr(L"Split view on. Click a pane to work in it."));
        }
    } else {
        if (secondary_watcher_) {
            secondary_watcher_->Stop();
        }
        active_pane_ = Pane::Primary;
        layout();
        if (announce) {
            show_status_message(core::tr(L"Split view off."));
        }
    }
    sidebar_.SetCurrentPath(path_for(focused_pane()));
    update_toolbar();
    notify_accessibility_structure(L"root");
    invalidate_all();
    if (persist) {
        save_settings();
    }
}

void MainWindow::restore_split_view() {
    if (!persist_session_ || !settings_.split_visible) {
        return;
    }
    // A folder that disappeared while the app was closed makes the saved split
    // fall back to the primary folder instead of showing an error at launch.
    std::wstring path = resolve_openable_folder(settings_.split_path);
    if (path.empty()) {
        path = current_path_;
    }
    if (path.empty()) {
        return;
    }
    secondary_path_ = std::move(path);
    secondary_history_.Reset(secondary_path_);
    apply_folder_view(secondary_list_, secondary_path_);
    set_split_visible(true, false, false);
}

void MainWindow::toggle_sidebar() {
    sidebar_visible_ = !sidebar_visible_;
    if (!sidebar_visible_) {
        sidebar_dragging_ = false;
        sidebar_hovered_ = false;
        sidebar_.OnMouseLeave();
        hide_tooltip();
    }
    layout();
    if (!sidebar_visible_ && focus_ == FocusArea::Sidebar) {
        set_focus_area(FocusArea::List);
    }
    show_status_message(sidebar_visible_ ? core::tr(L"Sidebar shown.")
                                         : core::tr(L"Sidebar hidden."));
    notify_accessibility_structure(L"root");
    invalidate_all();
    save_settings();
}

void MainWindow::resize_sidebar_to(float width) {
    const float maximum =
        std::max(kSidebarMinWidth, std::min(kSidebarMaxWidth, renderer_.width() * 0.45f));
    sidebar_width_dip_ =
        static_cast<int>(std::lround(std::clamp(width, kSidebarMinWidth, maximum)));
    layout();
}

void MainWindow::apply_folder_view(ui::FileListView& list, const std::wstring& path) {
    for (const core::FolderView& view : settings_.folder_views) {
        if (!core::paths_equal(view.path, path)) {
            continue;
        }
        ui::FileListView::ColumnWidths widths{};
        for (std::size_t index = 0; index < widths.size(); ++index) {
            widths[index] = static_cast<float>(std::clamp(view.column_widths[index], 0, 4096));
        }
        list.SetColumnWidths(widths);
        return;
    }
    list.ResetColumnWidths();
}

void MainWindow::remember_folder_view(const std::wstring& path,
                                      const ui::FileListView::ColumnWidths& widths) {
    if (path.empty()) {
        return;
    }
    core::FolderView entry;
    entry.path = path;
    for (std::size_t index = 0; index < widths.size(); ++index) {
        entry.column_widths[index] = static_cast<int>(widths[index] + 0.5f);
    }

    for (core::FolderView& existing : settings_.folder_views) {
        if (core::paths_equal(existing.path, entry.path)) {
            existing = std::move(entry);
            save_settings();
            return;
        }
    }
    settings_.folder_views.push_back(std::move(entry));
    if (settings_.folder_views.size() > 64) {
        settings_.folder_views.erase(settings_.folder_views.begin());
    }
    save_settings();
}

void MainWindow::start_load(bool keep_listing) {
    services::DirectoryLoader* loader = active_loader();
    if (loader == nullptr || tabs_.empty()) {
        return;
    }
    if (thumbnail_loader_) {
        thumbnail_loader_->CancelPending();
    }
    TabState& tab = tabs_[active_tab_];
    tab.path = current_path_;
    if (watcher_) {
        const bool in_archive = platform::locate_archive(current_path_).valid();
        watcher_->Watch(in_archive ? std::wstring{} : current_path_,
                        !in_archive && tab.search_active);
    }
    if (!keep_listing) {
        file_list_.SetListing(nullptr);
        tab.has_free_space = false;
        tab.free_bytes = 0;
        tab.total_bytes = 0;
        has_free_space_ = false;
        free_bytes_ = 0;
        total_bytes_ = 0;
    }
    file_list_.SetLoading(true);
    loading_ = true;
    tab.loading = true;
    preserve_selection_on_result_ = keep_listing;
    tab.token =
        loader->Load(current_path_,
                     core::EnumerationOptions{ settings_.show_hidden, settings_.show_system },
                     sort_);
    update_toolbar();
    invalidate_all();
}

void MainWindow::start_load_secondary(bool keep_listing) {
    if (!secondary_loader_ || secondary_path_.empty()) {
        return;
    }
    if (thumbnail_loader_) {
        thumbnail_loader_->CancelPending();
    }
    if (secondary_watcher_) {
        secondary_watcher_->Watch(platform::locate_archive(secondary_path_).valid()
                                      ? std::wstring{}
                                      : secondary_path_);
    }
    if (!keep_listing) {
        secondary_list_.SetListing(nullptr);
        secondary_has_free_space_ = false;
        secondary_free_bytes_ = 0;
        secondary_total_bytes_ = 0;
    }
    secondary_list_.SetLoading(true);
    secondary_loading_ = true;
    secondary_preserve_selection_on_result_ = keep_listing;
    secondary_token_ =
        secondary_loader_->Load(secondary_path_,
                                core::EnumerationOptions{ settings_.show_hidden,
                                                          settings_.show_system },
                                sort_);
    update_toolbar();
    invalidate_all();
}

services::DirectoryLoader* MainWindow::active_loader() {
    if (tabs_.empty()) {
        return nullptr;
    }
    TabState& tab = tabs_[active_tab_];
    if (!tab.loader) {
        tab.loader = std::make_unique<services::DirectoryLoader>(window_, kDirectoryMessage);
    }
    return tab.loader.get();
}

void MainWindow::request_path_completion() {
    if (!initialized_ || !completion_loader_ || !toolbar_.IsEditing() ||
        toolbar_.IsFiltering()) {
        return;
    }
    const std::wstring text = toolbar_.path_text();
    if (text == completion_text_) {
        return;
    }
    completion_text_ = text;
    const core::PathCompletionQuery query =
        core::completion_query(text, path_for(focused_pane()));
    if (query.directory.empty()) {
        completion_token_ = 0;
        toolbar_.ClearPathSuggestions();
        return;
    }
    // Suggestions follow the name order regardless of the list's current sort,
    // so typing is predictable.
    completion_token_ = completion_loader_->Load(
        query.directory,
        core::EnumerationOptions{ settings_.show_hidden, settings_.show_system },
        core::SortSpec{ core::SortKey::Name, true, false });
}

void MainWindow::on_completion_result() {
    if (!completion_loader_) {
        return;
    }
    services::DirectoryLoader::Outcome outcome;
    if (!completion_loader_->TryTake(outcome)) {
        return;
    }
    if (outcome.kind != services::DirectoryLoader::Outcome::Kind::Load ||
        outcome.token != completion_token_ || !toolbar_.IsEditing() ||
        toolbar_.IsFiltering()) {
        return;
    }
    const std::wstring text = toolbar_.path_text();
    if (text != completion_text_) {
        return;
    }

    std::vector<ui::Toolbar::PathSuggestion> suggestions;
    const core::PathCompletionQuery query =
        core::completion_query(text, path_for(focused_pane()));
    if (outcome.listing != nullptr && !query.directory.empty() &&
        core::paths_equal(outcome.listing->path, query.directory)) {
        for (std::uint32_t entry_index : outcome.listing->order) {
            if (entry_index >= outcome.listing->entries->size()) {
                continue;
            }
            const core::FileEntry& entry = (*outcome.listing->entries)[entry_index];
            if (!entry.is_directory || !core::matches_prefix(entry.name, query.prefix)) {
                continue;
            }
            suggestions.push_back(
                { entry.name, core::join_path(outcome.listing->path, entry.name) });
            if (suggestions.size() >= 8) {
                break;
            }
        }
    }
    const bool was_visible = toolbar_.showing_path_suggestions();
    toolbar_.SetPathSuggestions(text, std::move(suggestions));
    if (was_visible || toolbar_.showing_path_suggestions()) {
        notify_accessibility_structure(L"toolbar");
        invalidate_all();
    }
}

void MainWindow::on_directory_result() {
    if (tabs_.empty()) {
        return;
    }

    for (std::size_t index = 0; index < tabs_.size(); ++index) {
        TabState& tab = tabs_[index];
        if (!tab.loader) {
            continue;
        }
        services::DirectoryLoader::Outcome outcome;
        if (!tab.loader->TryTake(outcome)) {
            continue;
        }
        if (outcome.token != tab.token) {
            continue;
        }

        const bool active = index == active_tab_;
        tab.loading = false;

        if (outcome.kind == services::DirectoryLoader::Outcome::Kind::Load) {
            tab.has_free_space = outcome.has_free_space;
            tab.free_bytes = outcome.free_bytes;
            tab.total_bytes = outcome.total_bytes;
            if (active) {
                has_free_space_ = tab.has_free_space;
                free_bytes_ = tab.free_bytes;
                total_bytes_ = tab.total_bytes;
            }

            if (!outcome.error.empty() &&
                (!outcome.listing || outcome.listing->size() == 0)) {
                if (active) {
                    loading_ = false;
                    file_list_.SetLoading(false);
                    file_list_.SetError(outcome.error);
                    pending_select_name_.clear();
                    pending_rename_name_.clear();
                } else {
                    tab.view.error = outcome.error;
                    tab.view.listing.reset();
                    tab.view.loading = false;
                    tab.view.selected_names.clear();
                    tab.view.focus_name.clear();
                    tab.view.anchor_name.clear();
                    tab.pending_select_name.clear();
                    tab.pending_rename_name.clear();
                }
            } else if (outcome.listing) {
                if (active) {
                    loading_ = false;
                    file_list_.SetLoading(false);
                    file_list_.SetListing(outcome.listing, preserve_selection_on_result_);
                    if (!outcome.error.empty()) {
                        show_status_message(core::tr(L"Some items in this folder could not be read."));
                    }
                    if (!pending_select_name_.empty()) {
                        const std::wstring select_name = std::move(pending_select_name_);
                        pending_select_name_.clear();
                        const bool selected = file_list_.SelectEntryByName(select_name);
                        if (selected && pending_rename_name_ == select_name) {
                            pending_rename_name_.clear();
                            file_list_.BeginRenameFocused();
                        } else {
                            pending_rename_name_.clear();
                        }
                    }
                } else {
                    tab.view.listing = outcome.listing;
                    tab.view.error.clear();
                    tab.view.loading = false;
                }
            }
        } else if (outcome.kind == services::DirectoryLoader::Outcome::Kind::Search) {
            tab.search_running = false;
            const bool no_results =
                outcome.error.empty() && outcome.listing && outcome.listing->size() == 0;
            const std::wstring empty_title =
                no_results
                    ? core::tr(L"No results for \"{}\"", { tab.search_query })
                    : std::wstring();
            const std::wstring empty_hint =
                no_results ? core::tr(L"Try a different word or search another folder.")
                           : std::wstring();
            if (active) {
                file_list_.SetLoading(false);
                if (!outcome.error.empty() &&
                    (!outcome.listing || outcome.listing->size() == 0)) {
                    file_list_.SetError(outcome.error);
                } else if (outcome.listing) {
                    file_list_.SetListing(outcome.listing, false);
                    file_list_.SetEmptyMessage(empty_title, empty_hint);
                }
                invalidate_status();
            } else {
                tab.view.loading = false;
                tab.view.error = outcome.error;
                tab.view.listing = outcome.listing;
                tab.view.empty_title = empty_title;
                tab.view.empty_hint = empty_hint;
                tab.view.selected_names.clear();
                tab.view.focus_name.clear();
                tab.view.anchor_name.clear();
            }
        } else if (outcome.listing) {
            if (active) {
                file_list_.SetListing(outcome.listing, true);
            } else {
                tab.view.listing = outcome.listing;
                tab.view.error.clear();
                tab.view.loading = false;
            }
        }

        if (active) {
            loading_ = false;
            file_list_.SetLoading(false);
            if (!drop_destination_.empty()) {
                file_list_.SetDropDestination(drop_destination_);
            }
            preserve_selection_on_result_ = false;
            update_toolbar();
        }
    }

    if (accessibility_ != nullptr) {
        accessibility_->NotifyStructureChanged(L"pane.primary.list");
    }
    invalidate_all();
}

void MainWindow::on_secondary_result() {
    if (!secondary_loader_) {
        return;
    }
    services::DirectoryLoader::Outcome outcome;
    if (!secondary_loader_->TryTake(outcome)) {
        return;
    }
    if (outcome.token != secondary_token_) {
        return;
    }

    secondary_loading_ = false;
    secondary_list_.SetLoading(false);

    if (outcome.kind == services::DirectoryLoader::Outcome::Kind::Load) {
        secondary_has_free_space_ = outcome.has_free_space;
        secondary_free_bytes_ = outcome.free_bytes;
        secondary_total_bytes_ = outcome.total_bytes;

        if (!outcome.error.empty() &&
            (!outcome.listing || outcome.listing->size() == 0)) {
            secondary_list_.SetError(outcome.error);
            secondary_pending_select_name_.clear();
            secondary_pending_rename_name_.clear();
        } else if (outcome.listing) {
            secondary_list_.SetListing(outcome.listing,
                                       secondary_preserve_selection_on_result_);
            if (!outcome.error.empty() && focused_pane() == Pane::Secondary) {
                show_status_message(core::tr(L"Some items in this folder could not be read."));
            }
            if (!secondary_pending_select_name_.empty()) {
                const std::wstring select_name = std::move(secondary_pending_select_name_);
                secondary_pending_select_name_.clear();
                const bool selected = secondary_list_.SelectEntryByName(select_name);
                if (selected && secondary_pending_rename_name_ == select_name) {
                    secondary_pending_rename_name_.clear();
                    secondary_list_.BeginRenameFocused();
                } else {
                    secondary_pending_rename_name_.clear();
                }
            }
        }
    } else if (outcome.listing) {
        secondary_list_.SetListing(outcome.listing, true);
    }

    secondary_preserve_selection_on_result_ = false;
    if (split_visible_) {
        secondary_list_.SetDropDestination(drop_destination_);
    }
    update_toolbar();
    if (accessibility_ != nullptr) {
        accessibility_->NotifyStructureChanged(L"pane.secondary.list");
    }
    invalidate_all();
}

void MainWindow::go_back() {
    go_back(focused_pane());
}

void MainWindow::go_back(Pane pane) {
    if (pane == Pane::Secondary) {
        if (!split_visible_) {
            return;
        }
        const std::optional<std::wstring> path = secondary_history_.Back();
        if (!path) {
            return;
        }
        secondary_path_ = *path;
        if (!secondary_list_.filter().empty()) {
            secondary_list_.SetFilter({});
        }
        apply_folder_view(secondary_list_, secondary_path_);
        if (focused_pane() == Pane::Secondary) {
            sidebar_.SetCurrentPath(secondary_path_);
        }
        update_toolbar();
        start_load_secondary(false);
        return;
    }

    const std::optional<std::wstring> path = history_.Back();
    if (!path) {
        return;
    }
    if (!tabs_.empty() && tabs_[active_tab_].search_active) {
        end_search(false);
    }
    current_path_ = *path;
    if (!file_list_.filter().empty()) {
        file_list_.SetFilter({});
    }
    apply_folder_view(file_list_, current_path_);
    sidebar_.SetCurrentPath(path_for(focused_pane()));
    update_window_title();
    update_tab_strip();
    update_toolbar();
    start_load(false);
}

void MainWindow::go_forward() {
    go_forward(focused_pane());
}

void MainWindow::go_forward(Pane pane) {
    if (pane == Pane::Secondary) {
        if (!split_visible_) {
            return;
        }
        const std::optional<std::wstring> path = secondary_history_.Forward();
        if (!path) {
            return;
        }
        secondary_path_ = *path;
        if (!secondary_list_.filter().empty()) {
            secondary_list_.SetFilter({});
        }
        apply_folder_view(secondary_list_, secondary_path_);
        if (focused_pane() == Pane::Secondary) {
            sidebar_.SetCurrentPath(secondary_path_);
        }
        update_toolbar();
        start_load_secondary(false);
        return;
    }

    const std::optional<std::wstring> path = history_.Forward();
    if (!path) {
        return;
    }
    if (!tabs_.empty() && tabs_[active_tab_].search_active) {
        end_search(false);
    }
    current_path_ = *path;
    if (!file_list_.filter().empty()) {
        file_list_.SetFilter({});
    }
    apply_folder_view(file_list_, current_path_);
    sidebar_.SetCurrentPath(path_for(focused_pane()));
    update_window_title();
    update_tab_strip();
    update_toolbar();
    start_load(false);
}

void MainWindow::go_up() {
    go_up(focused_pane());
}

void MainWindow::go_up(Pane pane) {
    const std::wstring& path = path_for(pane);
    if (path.empty() || core::is_root_path(path)) {
        MessageBeep(MB_ICONASTERISK);
        return;
    }
    std::wstring parent = core::parent_path(path);
    if (pane == Pane::Secondary) {
        navigate_secondary_to(std::move(parent), true);
    } else {
        navigate_primary_to(std::move(parent), true);
    }
}

void MainWindow::refresh() {
    refresh_pane(focused_pane());
}

void MainWindow::refresh_pane(Pane pane) {
    // Keep an open Quick Look while a watcher refresh rebuilds the listing. If
    // the previewed item disappeared, the restored selection clears it.
    if (pane == Pane::Secondary) {
        if (split_visible_) {
            start_load_secondary(true);
        }
        return;
    }
    if (!tabs_.empty() && tabs_[active_tab_].search_active) {
        // A watcher notification can arrive between opening the search field
        // and typing the first character. Refreshing with an empty query used
        // to call start_search, which ended the search box instead of leaving
        // it open for the pending query.
        const TabState& tab = tabs_[active_tab_];
        if (!tab.search_running && !tab.search_query.empty()) {
            start_search(tab.search_query);
        }
        return;
    }
    start_load(true);
}

void MainWindow::store_active_tab() {
    if (tabs_.empty()) {
        return;
    }
    TabState& tab = tabs_[active_tab_];
    tab.path = current_path_;
    tab.history = history_;
    tab.view = file_list_.TakeSnapshot();
    tab.loading = loading_;
    tab.free_bytes = free_bytes_;
    tab.total_bytes = total_bytes_;
    tab.has_free_space = has_free_space_;
    tab.pending_select_name = pending_select_name_;
    tab.pending_rename_name = pending_rename_name_;
}

std::wstring MainWindow::tab_title(const std::wstring& path) const {
    if (path.empty()) {
        return core::tr(L"New tab");
    }
    if (core::is_root_path(path)) {
        std::wstring root = path;
        while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) {
            root.pop_back();
        }
        if (!root.empty()) {
            return root;
        }
    }
    std::wstring name = core::file_name(path);
    if (name.empty()) {
        name = path;
    }
    return name;
}

void MainWindow::update_tab_strip() {
    std::vector<ui::TabStripItem> items;
    std::vector<std::wstring> titles;
    items.reserve(tabs_.size());
    titles.reserve(tabs_.size());
    for (std::size_t index = 0; index < tabs_.size(); ++index) {
        const std::wstring& path = index == active_tab_ ? current_path_ : tabs_[index].path;
        std::wstring title = tab_title(path);
        items.push_back({ title, ui::Icon::Folder, index == active_tab_ });
        titles.push_back(std::move(title));
    }
    tab_strip_.SetTabs(std::move(items), active_tab_);
    const bool structure_changed = titles != accessibility_tab_titles_;
    accessibility_tab_titles_ = std::move(titles);
    if (accessibility_ == nullptr) {
        return;
    }
    if (structure_changed) {
        accessibility_->NotifyStructureChanged(L"tabs");
        return;
    }
    std::vector<std::wstring> selected;
    if (active_tab_ < accessibility_tab_titles_.size()) {
        selected.push_back(L"tab." + std::to_wstring(active_tab_));
    }
    accessibility_->NotifySelectionChanged(L"tabs", std::move(selected), std::nullopt);
}

void MainWindow::create_new_tab() {
    const std::wstring path = path_for(focused_pane());
    open_in_new_tab(path.empty() ? resolve_initial_path() : path);
}

void MainWindow::open_new_window(const std::wstring& folder) {
    std::wstring executable(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, executable.data(),
                                                static_cast<DWORD>(executable.size()));
        if (length == 0) {
            show_status_message(core::tr(L"A new window could not be opened."));
            return;
        }
        if (length < executable.size()) {
            executable.resize(length);
            break;
        }
        executable.resize(executable.size() * 2);
    }

    std::wstring command_line = core::quote_path_argument(executable) + L" --child";
    if (!folder.empty()) {
        command_line += L" " + core::quote_path_argument(folder);
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(executable.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0,
                       nullptr, nullptr, &startup, &process) == FALSE) {
        show_status_message(core::tr(L"A new window could not be opened."));
        return;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

void MainWindow::open_in_new_tab(const std::wstring& path) {
    if (tabs_.empty() || path.empty()) {
        return;
    }
    store_active_tab();

    TabState tab;
    tab.path = path;
    tab.history.Reset(path);
    tab.loader = std::make_unique<services::DirectoryLoader>(window_, kDirectoryMessage);
    tabs_.push_back(std::move(tab));

    active_tab_ = tabs_.size() - 1;
    activate_tab(active_tab_, false);
}

void MainWindow::open_in_split_view(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    if (!split_visible_) {
        toggle_split();
    }
    navigate_secondary_to(path, true);
    set_focused_pane(Pane::Secondary);
}

void MainWindow::reopen_closed_tab() {
    if (closed_tabs_.empty() || tabs_.empty()) {
        return;
    }
    ClosedTab closed = std::move(closed_tabs_.back());
    closed_tabs_.pop_back();
    store_active_tab();

    TabState tab;
    tab.path = closed.path;
    tab.history = std::move(closed.history);
    tab.loader = std::make_unique<services::DirectoryLoader>(window_, kDirectoryMessage);
    tabs_.push_back(std::move(tab));

    active_tab_ = tabs_.size() - 1;
    activate_tab(active_tab_, false);
}

void MainWindow::activate_tab(std::size_t index, bool save_current) {
    close_quick_look();
    if (index >= tabs_.size()) {
        return;
    }
    if (toolbar_.IsEditing()) {
        toolbar_.DismissActiveEditing();
        toolbar_.SetCaretVisible(false);
    }
    if (save_current && index == active_tab_) {
        return;
    }
    if (save_current) {
        store_active_tab();
    }

    active_tab_ = index;
    active_pane_ = Pane::Primary;
    TabState& tab = tabs_[active_tab_];
    current_path_ = tab.path;
    if (watcher_) {
        const bool in_archive = platform::locate_archive(current_path_).valid();
        watcher_->Watch(in_archive ? std::wstring{} : current_path_,
                        !in_archive && tab.search_active);
    }
    history_ = tab.history;
    loading_ = tab.loading;
    free_bytes_ = tab.free_bytes;
    total_bytes_ = tab.total_bytes;
    has_free_space_ = tab.has_free_space;
    pending_select_name_ = tab.pending_select_name;
    pending_rename_name_ = tab.pending_rename_name;

    drop_destination_.clear();
    sidebar_.SetDropPath({});
    file_list_.SetDropDestination({});
    file_list_.ApplySnapshot(tab.view);
    if (tab.view.column_widths == ui::FileListView::ColumnWidths{}) {
        apply_folder_view(file_list_, current_path_);
    }
    sidebar_.SetCurrentPath(current_path_);
    status_message_.clear();
    update_window_title();
    update_tab_strip();
    update_toolbar();

    if (!pending_select_name_.empty() && tab.view.listing) {
        const std::wstring select_name = std::move(pending_select_name_);
        pending_select_name_.clear();
        const bool selected = file_list_.SelectEntryByName(select_name);
        if (selected && pending_rename_name_ == select_name) {
            pending_rename_name_.clear();
            file_list_.BeginRenameFocused();
        } else {
            pending_rename_name_.clear();
        }
    }

    if (!loading_) {
        if (tab.search_active) {
            // Search results belong to the tab. Re-running the stored query
            // keeps the results in sync with the folder without dropping the
            // tab back into an unfiltered listing.
            if (tab.search_query.find_first_not_of(L" \t\r\n") != std::wstring::npos) {
                start_search(tab.search_query);
            }
        } else if (!tab.view.listing && tab.view.error.empty()) {
            start_load(false);
        } else if (tab.view.listing) {
            // The folder may have changed while this tab was inactive, when
            // the watcher belonged to another tab. Re-enumerate on activation
            // but keep the restored selection, scroll position and rows until
            // the fresh listing arrives.
            start_load(true);
        }
    }
    // The snapshot describes the previous tab until it is rebuilt, so clients
    // would read the old folder, rows and path after switching tabs.
    notify_accessibility_structure(L"root");
    invalidate_all();
}

void MainWindow::close_tab(std::size_t index) {
    if (index >= tabs_.size()) {
        return;
    }
    if (tabs_.size() == 1) {
        PostMessageW(window_, WM_CLOSE, 0, 0);
        return;
    }

    store_active_tab();
    if (closed_tabs_.size() >= 16) {
        closed_tabs_.erase(closed_tabs_.begin());
    }
    closed_tabs_.push_back({ tabs_[index].path, tabs_[index].history });
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(index));

    if (index < active_tab_) {
        --active_tab_;
    } else if (index == active_tab_ && active_tab_ >= tabs_.size()) {
        active_tab_ = tabs_.size() - 1;
    }

    activate_tab(active_tab_, false);
}

void MainWindow::move_tab(std::size_t from, std::size_t to) {
    if (from >= tabs_.size() || to >= tabs_.size() || from == to) {
        return;
    }
    store_active_tab();
    TabState moved = std::move(tabs_[from]);
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(from));
    tabs_.insert(tabs_.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));

    if (active_tab_ == from) {
        active_tab_ = to;
    } else if (from < active_tab_ && to >= active_tab_) {
        --active_tab_;
    } else if (from > active_tab_ && to <= active_tab_) {
        ++active_tab_;
    }
    update_tab_strip();
    save_settings();
    invalidate_all();
}

void MainWindow::switch_tab(int direction) {
    if (tabs_.size() < 2) {
        return;
    }
    const int count = static_cast<int>(tabs_.size());
    int next = static_cast<int>(active_tab_) + direction;
    if (next < 0) {
        next = count - 1;
    } else if (next >= count) {
        next = 0;
    }
    activate_tab(static_cast<std::size_t>(next), true);
}

void MainWindow::copy_selected_paths(Pane pane) {
    const std::vector<const core::FileEntry*> entries = list_for(pane).selected_entries();
    if (entries.empty()) {
        return;
    }

    std::wstring text;
    for (const core::FileEntry* entry : entries) {
        if (entry == nullptr) {
            continue;
        }
        if (!text.empty()) {
            text += L"\r\n";
        }
        text += entry_full_path(path_for(pane), *entry);
    }

    if (platform::set_clipboard_text(window_, text)) {
        show_status_message(entries.size() == 1 ? core::tr(L"Path copied.")
                                                : core::tr(L"Paths copied."));
    } else {
        show_status_message(core::tr(L"The path could not be copied."));
    }
}

void MainWindow::copy_selection(Pane pane, bool move) {
    if (pane_in_archive(pane)) {
        show_status_message(core::tr(
            L"Copy and cut aren't available inside archives. Use Extract here instead."));
        return;
    }
    const std::vector<const core::FileEntry*> entries = list_for(pane).selected_entries();
    if (entries.empty()) {
        return;
    }

    std::vector<std::wstring> paths;
    paths.reserve(entries.size());
    for (const core::FileEntry* entry : entries) {
        if (entry != nullptr) {
            paths.push_back(entry_full_path(path_for(pane), *entry));
        }
    }
    if (paths.empty()) {
        return;
    }

    if (!platform::set_file_clipboard(window_, paths, move)) {
        show_status_message(core::tr(L"The clipboard could not be updated."));
        return;
    }
    show_status_message(
        move ? core::count_message(paths.size(), L"1 item cut.", L"{} items cut.")
             : core::count_message(paths.size(), L"1 item copied.", L"{} items copied."));
}

void MainWindow::copy_or_move_selection_to(Pane pane, bool move) {
    if (pane_in_archive(pane)) {
        show_status_message(core::tr(
            L"Copy and cut aren't available inside archives. Use Extract here instead."));
        return;
    }
    const std::vector<const core::FileEntry*> entries = list_for(pane).selected_entries();
    if (entries.empty()) {
        return;
    }

    const std::wstring source_folder = path_for(pane);
    struct Candidate {
        std::wstring path;
        bool directory = false;
    };
    std::vector<Candidate> sources;
    sources.reserve(entries.size());
    for (const core::FileEntry* entry : entries) {
        if (entry == nullptr) {
            continue;
        }
        const std::wstring path = entry_full_path(source_folder, *entry);
        if (path.empty()) {
            continue;
        }
        const bool duplicate =
            std::ranges::any_of(sources, [&](const Candidate& existing) {
                return core::paths_equal(existing.path, path);
            });
        if (!duplicate) {
            sources.push_back({ path, entry->is_directory });
        }
    }
    if (sources.empty()) {
        return;
    }

    std::wstring destination;
    if (!platform::pick_folder(window_, core::tr(L"Select a destination folder"),
                               source_folder, destination) ||
        destination.empty()) {
        return;
    }

    std::vector<std::wstring> accepted;
    accepted.reserve(sources.size());
    for (const Candidate& source : sources) {
        if (core::paths_equal(source.path, destination) ||
            (source.directory && is_path_within(destination, source.path))) {
            platform::show_operation_error(
                window_,
                move ? core::tr(L"A folder can't be moved into itself.")
                     : core::tr(L"A folder can't be copied into itself."),
                core::tr(L"Choose a different destination and try again."));
            return;
        }
        if (move && core::paths_equal(core::parent_path(source.path), destination)) {
            continue;
        }
        accepted.push_back(source.path);
    }
    if (accepted.empty()) {
        show_status_message(core::tr(L"The items are already in this folder."));
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    const bool started =
        move ? platform::move_items(window_, accepted, destination, operation_id, error)
             : platform::copy_items(window_, accepted, destination, operation_id, error);
    if (!started) {
        platform::show_operation_error(
            window_,
            move ? core::tr(L"The items could not be moved.")
                 : core::tr(L"The items could not be copied."),
            error);
        return;
    }

    rename_history_.Clear();
    active_operations_[operation_id] =
        move ? core::count_message(accepted.size(), L"1 item moved.", L"{} items moved.")
             : core::count_message(accepted.size(), L"1 item copied.", L"{} items copied.");
    show_status_message(
        move ? core::count_message(accepted.size(), L"Moving 1 item…", L"Moving {} items…")
             : core::count_message(accepted.size(), L"Copying 1 item…", L"Copying {} items…"));
}

void MainWindow::paste_clipboard(Pane pane) {
    if (search_active_for(pane)) {
        show_status_message(core::tr(L"Exit search to paste items."));
        return;
    }
    paste_clipboard_to(pane, path_for(pane));
}

void MainWindow::paste_clipboard_to(Pane pane, std::wstring destination) {
    if (destination.empty()) {
        return;
    }
    const bool in_archive = platform::locate_archive(destination).valid();
    const std::optional<platform::FileClipboard> clipboard =
        platform::read_file_clipboard(window_);
    if (!clipboard) {
        show_status_message(core::tr(L"There is nothing to paste."));
        return;
    }
    if (in_archive && clipboard->move) {
        show_status_message(core::tr(
            L"Moving into an archive isn't supported. Copy the items instead."));
        return;
    }

    std::vector<std::wstring> paths;
    std::unordered_set<std::wstring> seen;
    for (const std::wstring& raw_path : clipboard->paths) {
        const std::wstring source = core::normalize_path(raw_path);
        if (source.empty() || !seen.insert(source).second) {
            continue;
        }

        const DWORD attributes = GetFileAttributesW(core::to_extended_path(source).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            platform::show_operation_error(
                window_, core::tr(L"Some items could not be found."),
                core::tr(L"\"{}\" is no longer available. Nothing was changed.",
                         { core::file_name(source) }));
            return;
        }
        if (clipboard->move) {
            if (core::paths_equal(core::parent_path(source), destination)) {
                continue;
            }
            if (core::paths_equal(source, destination) ||
                ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                 is_path_within(destination, source))) {
                platform::show_operation_error(
                    window_, core::tr(L"A folder can't be moved into itself."),
                    core::tr(L"Choose a different destination and try again."));
                return;
            }
        }
        paths.push_back(source);
    }

    if (paths.empty()) {
        show_status_message(clipboard->move ? core::tr(L"The items are already in this folder.")
                                            : core::tr(L"There is nothing to paste."));
        return;
    }

    if (in_archive) {
        const core::DirectoryListing* listing = list_for(pane).listing();
        std::vector<std::wstring> planned_names;
        planned_names.reserve(paths.size());
        const auto same_name = [](std::wstring_view left, std::wstring_view right) {
            if (left.size() != right.size()) {
                return false;
            }
            return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                        right.data(), static_cast<int>(right.size()), TRUE) ==
                   CSTR_EQUAL;
        };
        for (const std::wstring& path : paths) {
            const std::wstring name = core::file_name(path);
            bool exists = false;
            if (listing != nullptr && listing->entries != nullptr) {
                for (const core::FileEntry& entry : *listing->entries) {
                    if (same_name(entry.name, name)) {
                        exists = true;
                        break;
                    }
                }
            }
            if (!exists) {
                for (const std::wstring& planned : planned_names) {
                    if (same_name(planned, name)) {
                        exists = true;
                        break;
                    }
                }
            }
            if (exists) {
                show_status_message(
                    core::tr(L"\"{}\" already exists in the archive.", { name }));
                return;
            }
            planned_names.push_back(name);
        }
    }

    const bool move = clipboard->move;
    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    const bool started =
        in_archive
            ? platform::paste_into_archive(window_, destination, paths, operation_id, error)
            : move ? platform::move_items(window_, paths, destination, operation_id, error)
                   : platform::copy_items(window_, paths, destination, operation_id, error);
    if (!started) {
        platform::show_operation_error(
            window_,
            move ? core::tr(L"The items could not be moved.")
                 : core::tr(L"The items could not be copied."),
            error);
        return;
    }

    rename_history_.Clear();
    if (move) {
        // A successful cut-paste should not leave the moved items on the
        // clipboard, where a second paste would report them as missing. The
        // sequence guards against clearing anything copied while this ran.
        move_clipboard_sequences_[operation_id] = clipboard->sequence;
    }
    active_operations_[operation_id] =
        move ? core::count_message(paths.size(), L"1 item moved.", L"{} items moved.")
             : core::count_message(paths.size(), L"1 item copied.", L"{} items copied.");
    show_status_message(
        move ? core::count_message(paths.size(), L"Moving 1 item…", L"Moving {} items…")
             : core::count_message(paths.size(), L"Copying 1 item…", L"Copying {} items…"));
}

void MainWindow::delete_selection(Pane pane, bool permanent) {
    const bool in_archive = pane_in_archive(pane);
    const std::vector<const core::FileEntry*> entries =
        list_for(pane).selected_entries();
    if (entries.empty()) {
        return;
    }

    std::vector<std::wstring> paths;
    paths.reserve(entries.size());
    for (const core::FileEntry* entry : entries) {
        if (entry != nullptr) {
            paths.push_back(entry_full_path(path_for(pane), *entry));
        }
    }
    if (paths.empty()) {
        return;
    }

    std::wstring instruction;
    if (entries.size() == 1) {
        instruction = in_archive
                          ? core::tr(L"Delete \"{}\" from the archive permanently?",
                                     { entries.front()->name })
                          : permanent
                                ? core::tr(L"Delete \"{}\" permanently?", { entries.front()->name })
                                : core::tr(L"Move \"{}\" to the Recycle Bin?",
                                           { entries.front()->name });
    } else {
        const std::wstring label = item_count_label(paths.size());
        instruction = in_archive
                          ? core::tr(L"Delete {} from the archive permanently?", { label })
                          : permanent ? core::tr(L"Delete {} permanently?", { label })
                                      : core::tr(L"Move {} to the Recycle Bin?", { label });
    }
    const std::wstring content =
        in_archive ? core::tr(L"Items deleted from an archive can't be restored.")
                   : permanent ? core::tr(L"This action can't be undone.")
                               : core::tr(L"You can restore the items from the Recycle Bin.");
    const std::wstring accept = (permanent || in_archive) ? core::tr(L"Delete permanently")
                                                          : core::tr(L"Move to Recycle Bin");
    if (!platform::confirm_dangerous_operation(window_, instruction, content, accept)) {
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    const bool delete_permanently = permanent || in_archive;
    if (!platform::delete_items(window_, paths, delete_permanently, operation_id, error)) {
        platform::show_operation_error(window_, core::tr(L"The items could not be deleted."), error);
        return;
    }

    rename_history_.Clear();
    active_operations_[operation_id] =
        delete_permanently
            ? core::count_message(paths.size(), L"1 item deleted.", L"{} items deleted.")
            : core::count_message(paths.size(), L"1 item moved to the Recycle Bin.",
                                  L"{} items moved to the Recycle Bin.");
    show_status_message(
        delete_permanently
            ? core::count_message(paths.size(), L"Deleting 1 item…", L"Deleting {} items…")
            : core::count_message(paths.size(), L"Moving 1 item to the Recycle Bin…",
                                  L"Moving {} items to the Recycle Bin…"));
}

void MainWindow::begin_rename() {
    if (pane_in_archive(focused_pane()) && search_active_for(focused_pane())) {
        show_status_message(core::tr(L"Exit search to rename items inside an archive."));
        return;
    }
    if (pane_in_archive(focused_pane()) && list_for(focused_pane()).selected_count() > 1) {
        show_status_message(core::tr(L"Rename one item at a time inside an archive."));
        return;
    }
    if (search_active_for(focused_pane())) {
        const std::vector<const core::FileEntry*> selection =
            list_for(focused_pane()).selected_entries();
        if (selection.size() != 1) {
            show_status_message(core::tr(L"Exit search to rename multiple items."));
            return;
        }
        const std::wstring& relative = selection.front()->name;
        if (relative.find(L'\\') != std::wstring::npos) {
            const std::wstring full = core::join_path(path_for(focused_pane()), relative);
            const std::wstring parent = core::parent_path(full);
            const std::wstring name = core::file_name(full);
            navigate_primary_to(parent, true);
            pending_select_name_ = name;
            pending_rename_name_ = name;
            return;
        }
    }
    const std::size_t count = list_for(focused_pane()).selected_count();
    if (count == 0) {
        show_status_message(core::tr(L"Select an item to rename."));
        return;
    }
    close_quick_look();
    if (list_for(focused_pane()).BeginRenameFocused()) {
        set_focus_area(FocusArea::List);
        caret_visible_ = true;
        if (count > 1) {
            show_status_message(core::tr(L"Type a base name; Enter renames all selected items."));
        }
        invalidate_all();
    }
}

void MainWindow::create_folder(Pane pane) {
    if (search_active_for(pane)) {
        show_status_message(core::tr(L"Exit search to create items."));
        return;
    }
    if (pane_in_archive(pane)) {
        create_item_in_archive(pane, true);
        return;
    }
    const std::wstring folder = path_for(pane);
    if (folder.empty()) {
        return;
    }

    std::wstring name = core::tr(L"New folder");
    std::wstring path = core::join_path(folder, name);
    int suffix = 2;
    while (GetFileAttributesW(core::to_extended_path(path).c_str()) != INVALID_FILE_ATTRIBUTES) {
        name = core::tr(L"New folder ({})", { std::to_wstring(suffix) });
        path = core::join_path(folder, name);
        ++suffix;
    }

    if (CreateDirectoryW(core::to_extended_path(path).c_str(), nullptr) == FALSE) {
        platform::show_operation_error(window_, core::tr(L"The folder could not be created."),
                                       platform::format_win32_error(GetLastError()));
        return;
    }

    if (pane == Pane::Secondary) {
        secondary_pending_select_name_ = name;
        secondary_pending_rename_name_ = name;
    } else {
        pending_select_name_ = name;
        pending_rename_name_ = name;
    }
    set_focus_area(FocusArea::List);
    show_status_message(core::tr(L"Folder created."));
    refresh_pane(pane);
}

void MainWindow::create_text_file(Pane pane) {
    if (search_active_for(pane)) {
        show_status_message(core::tr(L"Exit search to create items."));
        return;
    }
    if (pane_in_archive(pane)) {
        create_item_in_archive(pane, false);
        return;
    }
    const std::wstring folder = path_for(pane);
    if (folder.empty()) {
        return;
    }

    std::wstring name = core::tr(L"New text document.txt");
    std::wstring path = core::join_path(folder, name);
    int suffix = 2;
    while (GetFileAttributesW(core::to_extended_path(path).c_str()) != INVALID_FILE_ATTRIBUTES) {
        name = core::tr(L"New text document ({}).txt", { std::to_wstring(suffix) });
        path = core::join_path(folder, name);
        ++suffix;
    }

    const HANDLE file =
        CreateFileW(core::to_extended_path(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        platform::show_operation_error(window_, core::tr(L"The file could not be created."),
                                       platform::format_win32_error(GetLastError()));
        return;
    }
    CloseHandle(file);

    if (pane == Pane::Secondary) {
        secondary_pending_select_name_ = name;
        secondary_pending_rename_name_ = name;
    } else {
        pending_select_name_ = name;
        pending_rename_name_ = name;
    }
    set_focus_area(FocusArea::List);
    show_status_message(core::tr(L"Text file created."));
    refresh_pane(pane);
}

void MainWindow::create_item_in_archive(Pane pane, bool directory) {
    if (search_active_for(pane)) {
        show_status_message(core::tr(L"Exit search to create items."));
        return;
    }
    const std::wstring folder = path_for(pane);
    if (folder.empty()) {
        return;
    }

    const auto taken = [&](const std::wstring& candidate) {
        const auto listing = list_for(pane).listing_shared();
        if (!listing || !listing->entries) {
            return false;
        }
        for (const core::FileEntry& entry : *listing->entries) {
            if (CompareStringOrdinal(entry.name.c_str(), static_cast<int>(entry.name.size()),
                                     candidate.c_str(), static_cast<int>(candidate.size()),
                                     TRUE) == CSTR_EQUAL) {
                return true;
            }
        }
        return false;
    };

    std::wstring name = directory ? core::tr(L"New folder")
                                  : core::tr(L"New text document.txt");
    int suffix = 2;
    while (taken(name)) {
        name = directory
                   ? core::tr(L"New folder ({})", { std::to_wstring(suffix) })
                   : core::tr(L"New text document ({}).txt", { std::to_wstring(suffix) });
        ++suffix;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    if (!platform::create_archive_item(window_, folder, name, directory, operation_id, error)) {
        platform::show_operation_error(
            window_,
            directory ? core::tr(L"The folder could not be created.")
                      : core::tr(L"The file could not be created."),
            error);
        return;
    }

    if (pane == Pane::Secondary) {
        secondary_pending_select_name_ = name;
        secondary_pending_rename_name_ = name;
    } else {
        pending_select_name_ = name;
        pending_rename_name_ = name;
    }
    active_operations_[operation_id] = core::tr(L"Created \"{}\".", { name });
    set_focus_area(FocusArea::List);
    show_status_message(core::tr(L"Creating \"{}\"…", { name }));
}

void MainWindow::compress_selection(Pane pane) {
    if (search_active_for(pane)) {
        show_status_message(core::tr(L"Exit search to compress items."));
        return;
    }

    const std::vector<const core::FileEntry*> entries = list_for(pane).selected_entries();
    if (entries.empty()) {
        return;
    }
    const std::wstring folder = path_for(pane);
    if (folder.empty()) {
        return;
    }

    std::vector<std::wstring> paths;
    paths.reserve(entries.size());
    for (const core::FileEntry* entry : entries) {
        if (entry != nullptr) {
            paths.push_back(entry_full_path(folder, *entry));
        }
    }
    if (paths.empty()) {
        return;
    }

    const bool in_archive = pane_in_archive(pane);
    std::wstring base = entries.size() == 1 ? entries.front()->name
                                           : core::file_name(folder);
    if (entries.size() == 1 && !entries.front()->is_directory) {
        const std::size_t dot = base.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            base.resize(dot);
        }
    } else if (entries.size() > 1 && in_archive) {
        const platform::ArchiveLocation location = platform::locate_archive(folder);
        if (location.valid() && location.internal.empty() && base.size() > 4 &&
            CompareStringOrdinal(base.c_str() + base.size() - 4, 4, L".zip", 4, TRUE) ==
                CSTR_EQUAL) {
            base.resize(base.size() - 4);
        }
    }
    if (base.empty()) {
        base = core::tr(L"Archive");
    }

    if (in_archive) {
        const auto taken = [&](const std::wstring& candidate) {
            const auto listing = list_for(pane).listing_shared();
            if (!listing || !listing->entries) {
                return true;
            }
            for (const core::FileEntry& entry : *listing->entries) {
                if (CompareStringOrdinal(entry.name.c_str(),
                                         static_cast<int>(entry.name.size()),
                                         candidate.c_str(),
                                         static_cast<int>(candidate.size()), TRUE) ==
                    CSTR_EQUAL) {
                    return true;
                }
            }
            return false;
        };

        std::wstring archive_name = base + L".zip";
        int suffix = 2;
        while (taken(archive_name)) {
            archive_name =
                base + L" (" + std::to_wstring(suffix) + L").zip";
            ++suffix;
        }

        const UINT_PTR operation_id = next_operation_id_++;
        std::wstring error;
        if (!platform::compress_archive_items(window_, folder, paths, archive_name,
                                              operation_id, error)) {
            platform::show_operation_error(
                window_, core::tr(L"The items could not be compressed."), error);
            return;
        }

        if (pane == Pane::Secondary) {
            secondary_pending_select_name_ = archive_name;
        } else {
            pending_select_name_ = archive_name;
        }
        active_operations_[operation_id] = core::tr(L"Created \"{}\".", { archive_name });
        show_status_message(core::count_message(paths.size(), L"Compressing 1 item…",
                                                L"Compressing {} items…"));
        return;
    }

    std::wstring archive = core::join_path(folder, base + L".zip");
    int suffix = 2;
    while (GetFileAttributesW(core::to_extended_path(archive).c_str()) !=
           INVALID_FILE_ATTRIBUTES) {
        archive = core::join_path(folder, base + L" (" + std::to_wstring(suffix) + L").zip");
        ++suffix;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    if (!platform::compress_items(window_, paths, archive, operation_id, error)) {
        platform::show_operation_error(window_, core::tr(L"The items could not be compressed."),
                                       error);
        return;
    }

    const std::wstring name = core::file_name(archive);
    if (pane == Pane::Secondary) {
        secondary_pending_select_name_ = name;
    } else {
        pending_select_name_ = name;
    }
    active_operations_[operation_id] = core::tr(L"Created \"{}\".", { name });
    show_status_message(core::count_message(paths.size(), L"Compressing 1 item…",
                                            L"Compressing {} items…"));
}

void MainWindow::create_shortcut_for_entry(Pane pane, const core::FileEntry& entry) {
    if (pane_in_archive(pane)) {
        show_status_message(core::tr(L"Shortcuts can't be created inside an archive."));
        return;
    }
    const std::wstring folder = path_for(pane);
    const std::wstring target = entry_full_path(folder, entry);
    if (target.empty() || folder.empty()) {
        return;
    }

    const std::wstring name = core::file_name(entry.name);
    std::wstring base = core::tr(L"{} - Shortcut", { name });
    std::wstring shortcut = core::join_path(folder, base + L".lnk");
    int suffix = 2;
    while (GetFileAttributesW(core::to_extended_path(shortcut).c_str()) !=
           INVALID_FILE_ATTRIBUTES) {
        base = core::tr(L"{} - Shortcut ({})", { name, std::to_wstring(suffix) });
        shortcut = core::join_path(folder, base + L".lnk");
        ++suffix;
    }

    std::wstring error;
    if (!platform::create_shortcut(target, shortcut, error)) {
        platform::show_operation_error(window_, core::tr(L"The shortcut could not be created."), error);
        return;
    }

    if (pane == Pane::Secondary) {
        secondary_pending_select_name_ = base + L".lnk";
    } else {
        pending_select_name_ = base + L".lnk";
    }
    show_status_message(core::tr(L"Shortcut created."));
    refresh_pane(pane);
}

void MainWindow::extract_archive_to_new_folder(const std::wstring& archive, Pane pane) {
    if (archive.empty()) {
        return;
    }
    const std::wstring parent = core::parent_path(archive);
    if (parent.empty()) {
        return;
    }

    std::wstring base = core::file_name(archive);
    if (base.size() > 4) {
        base.resize(base.size() - 4);
    } else {
        base.clear();
    }
    if (base.empty()) {
        base = core::tr(L"Archive");
    }

    std::wstring destination_name = base;
    std::wstring destination = core::join_path(parent, destination_name);
    int suffix = 2;
    while (GetFileAttributesW(core::to_extended_path(destination).c_str()) !=
           INVALID_FILE_ATTRIBUTES) {
        destination_name = base + L" (" + std::to_wstring(suffix) + L")";
        destination = core::join_path(parent, destination_name);
        ++suffix;
    }

    if (CreateDirectoryW(core::to_extended_path(destination).c_str(), nullptr) == FALSE) {
        platform::show_operation_error(window_, core::tr(L"The archive could not be extracted."),
                                       platform::format_win32_error(GetLastError()));
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    if (!platform::extract_archive(window_, archive, destination, operation_id, error)) {
        RemoveDirectoryW(core::to_extended_path(destination).c_str());
        platform::show_operation_error(window_, core::tr(L"The archive could not be extracted."), error);
        return;
    }

    if (core::paths_equal(path_for(pane), parent)) {
        if (pane == Pane::Secondary) {
            secondary_pending_select_name_ = destination_name;
        } else {
            pending_select_name_ = destination_name;
        }
    }
    const std::wstring name = core::file_name(archive);
    active_operations_[operation_id] = core::tr(L"Extracted {}.", { name });
    show_status_message(core::tr(L"Extracting {}…", { name }));
}

void MainWindow::extract_zip_entry(Pane pane, const core::FileEntry& entry) {
    if (pane_in_archive(pane) || entry.name.size() <= 4) {
        return;
    }
    const std::wstring folder = path_for(pane);
    if (folder.empty()) {
        return;
    }
    extract_archive_to_new_folder(core::join_path(folder, entry.name), pane);
}

void MainWindow::extract_current_archive(Pane pane) {
    const platform::ArchiveLocation location = platform::locate_archive(path_for(pane));
    if (!location.valid()) {
        return;
    }
    if (location.internal.empty()) {
        extract_archive_to_new_folder(location.archive, pane);
        return;
    }

    std::wstring base = location.internal;
    const std::size_t separator = base.find_last_of(L"\\/");
    if (separator != std::wstring::npos) {
        base = base.substr(separator + 1);
    }
    if (base.size() > 4 &&
        CompareStringOrdinal(base.c_str() + base.size() - 4, 4, L".zip", 4, TRUE) ==
            CSTR_EQUAL) {
        base.resize(base.size() - 4);
    }
    if (base.empty()) {
        base = core::tr(L"Archive");
    }
    const std::wstring parent = core::parent_path(location.archive);
    if (parent.empty()) {
        return;
    }

    std::wstring destination_name = base;
    std::wstring destination = core::join_path(parent, destination_name);
    int suffix = 2;
    while (GetFileAttributesW(core::to_extended_path(destination).c_str()) !=
           INVALID_FILE_ATTRIBUTES) {
        destination_name = base + L" (" + std::to_wstring(suffix) + L")";
        destination = core::join_path(parent, destination_name);
        ++suffix;
    }

    if (CreateDirectoryW(core::to_extended_path(destination).c_str(), nullptr) == FALSE) {
        platform::show_operation_error(window_, core::tr(L"The archive could not be extracted."),
                                       platform::format_win32_error(GetLastError()));
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    if (!platform::extract_archive(window_, path_for(pane), destination, operation_id, error)) {
        RemoveDirectoryW(core::to_extended_path(destination).c_str());
        platform::show_operation_error(window_, core::tr(L"The archive could not be extracted."),
                                       error);
        return;
    }

    active_operations_[operation_id] = core::tr(L"Extracted {}.", { base });
    show_status_message(core::tr(L"Extracting {}…", { base }));
}

void MainWindow::extract_archive_to_chosen_folder(const std::wstring& archive,
                                                  const std::wstring& source, Pane pane) {
    if (archive.empty() || source.empty()) {
        return;
    }
    std::wstring destination;
    if (!platform::pick_folder(window_, core::tr(L"Select a destination folder"),
                               core::parent_path(archive), destination)) {
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    if (!platform::extract_archive(window_, source, destination, operation_id, error)) {
        platform::show_operation_error(window_, core::tr(L"The archive could not be extracted."),
                                       error);
        return;
    }

    std::wstring name = core::file_name(source);
    if (name.empty()) {
        name = core::file_name(archive);
    }
    active_operations_[operation_id] = core::tr(L"Extracted {}.", { name });
    show_status_message(core::tr(L"Extracting {}…", { name }));
    refresh_pane(pane);
}

void MainWindow::extract_archive_selection_to_chosen_folder(Pane pane) {
    const platform::ArchiveLocation location = platform::locate_archive(path_for(pane));
    if (!location.valid()) {
        return;
    }
    const std::vector<const core::FileEntry*> entries = list_for(pane).selected_entries();
    if (entries.empty()) {
        return;
    }

    std::vector<std::wstring> items;
    items.reserve(entries.size());
    for (const core::FileEntry* entry : entries) {
        if (entry != nullptr) {
            items.push_back(entry_full_path(path_for(pane), *entry));
        }
    }
    if (items.empty()) {
        return;
    }

    std::wstring destination;
    if (!platform::pick_folder(window_, core::tr(L"Select a destination folder"),
                               core::parent_path(location.archive), destination)) {
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    if (!platform::extract_archive_items(window_, items, destination, operation_id, error)) {
        platform::show_operation_error(window_, core::tr(L"The items could not be extracted."),
                                       error);
        return;
    }

    active_operations_[operation_id] =
        core::count_message(items.size(), L"1 item extracted.", L"{} items extracted.");
    show_status_message(core::count_message(items.size(), L"Extracting 1 item…",
                                            L"Extracting {} items…"));
}

void MainWindow::extract_archive_selection(Pane pane) {
    const platform::ArchiveLocation location = platform::locate_archive(path_for(pane));
    if (!location.valid()) {
        return;
    }
    const std::vector<const core::FileEntry*> entries = list_for(pane).selected_entries();
    if (entries.empty()) {
        return;
    }

    std::vector<std::wstring> items;
    items.reserve(entries.size());
    for (const core::FileEntry* entry : entries) {
        if (entry != nullptr) {
            items.push_back(entry_full_path(path_for(pane), *entry));
        }
    }
    if (items.empty()) {
        return;
    }

    const std::wstring destination = core::parent_path(location.archive);
    if (destination.empty()) {
        show_status_message(core::tr(L"The archive's folder is no longer available."));
        return;
    }

    const UINT_PTR operation_id = next_operation_id_++;
    std::wstring error;
    if (!platform::extract_archive_items(window_, items, destination, operation_id, error)) {
        platform::show_operation_error(window_, core::tr(L"The items could not be extracted."), error);
        return;
    }

    const std::wstring archive_name = core::file_name(location.archive);
    active_operations_[operation_id] =
        core::count_message(items.size(), L"1 item extracted.", L"{} items extracted.");
    show_status_message(
        items.size() == 1
            ? core::tr(L"Extracting 1 item next to {}…", { archive_name })
            : core::tr(L"Extracting {} items next to {}…",
                       { std::to_wstring(items.size()), archive_name }));
}

void MainWindow::rename_entry(Pane pane, const core::FileEntry& entry,
                              const std::wstring& new_name) {
    const std::wstring folder = path_for(pane);
    const std::wstring old_path = entry_full_path(folder, entry);
    if (entry.name == new_name) {
        return;
    }

    if (pane_in_archive(pane)) {
        const core::DirectoryListing* listing = list_for(pane).listing();
        if (listing != nullptr && listing->entries != nullptr) {
            const auto same_name = [](std::wstring_view left, std::wstring_view right) {
                if (left.size() != right.size()) {
                    return false;
                }
                return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                            right.data(), static_cast<int>(right.size()),
                                            TRUE) == CSTR_EQUAL;
            };
            for (const core::FileEntry& other : *listing->entries) {
                // The entry being renamed is not a collision, including when
                // only its letter case changes.
                if (core::paths_equal(entry_full_path(folder, other), old_path)) {
                    continue;
                }
                if (same_name(other.name, new_name)) {
                    platform::show_operation_error(
                        window_, core::tr(L"The item could not be renamed."),
                        core::tr(L"\"{}\" already exists in the archive.", { new_name }));
                    return;
                }
            }
        }

        const UINT_PTR operation_id = next_operation_id_++;
        std::wstring start_error;
        if (!platform::rename_archive_entry(window_, old_path, new_name, operation_id,
                                            start_error)) {
            platform::show_operation_error(window_, core::tr(L"The item could not be renamed."),
                                           start_error);
            return;
        }

        rename_history_.Clear();
        renamed_operation_paths_[operation_id] = {
            old_path, core::join_path(core::parent_path(old_path), new_name)
        };
        active_operations_[operation_id] = core::tr(L"Renamed to \"{}\".", { new_name });
        show_status_message(core::tr(L"Renaming to \"{}\"…", { new_name }));
        if (pane == Pane::Secondary) {
            secondary_pending_select_name_ = new_name;
            secondary_pending_rename_name_.clear();
        } else {
            pending_select_name_ = new_name;
            pending_rename_name_.clear();
        }
        return;
    }

    std::wstring error;
    if (!platform::rename_item(old_path, new_name, error)) {
        platform::show_operation_error(window_, core::tr(L"The item could not be renamed."), error);
        return;
    }
    remap_renamed_paths({ { old_path, core::join_path(folder, new_name) } });

    bool recorded = false;
    if (entry.name != new_name) {
        rename_history_.Push({ folder, { { entry.name, new_name } } });
        recorded = true;
    }

    if (pane == Pane::Secondary) {
        secondary_pending_select_name_ = new_name;
        secondary_pending_rename_name_.clear();
    } else {
        pending_select_name_ = new_name;
        pending_rename_name_.clear();
    }
    show_status_message(recorded
                            ? core::tr(L"Renamed to \"{}\". Ctrl+Z to undo.", { new_name })
                            : core::tr(L"Renamed to \"{}\".", { new_name }));
    refresh_pane(pane);
}

void MainWindow::batch_rename_entries(Pane pane,
                                      const std::vector<const core::FileEntry*>& entries,
                                      const std::wstring& base,
                                      const std::wstring& anchor_name) {
    if (pane_in_archive(pane) || search_active_for(pane)) {
        return;
    }
    ui::FileListView& list = list_for(pane);
    const core::DirectoryListing* listing = list.listing();
    if (listing == nullptr || listing->entries == nullptr || entries.size() < 2) {
        return;
    }

    std::vector<core::BatchRenameTarget> targets;
    targets.reserve(entries.size());
    for (const core::FileEntry* entry : entries) {
        targets.push_back({ entry->name, entry->is_directory });
    }
    std::vector<std::wstring> folder_names;
    folder_names.reserve(listing->entries->size());
    for (const core::FileEntry& entry : *listing->entries) {
        folder_names.push_back(entry.name);
    }

    const core::BatchRenamePlan plan = core::plan_batch_rename(targets, folder_names, base);
    if (plan.error != core::FileNameError::None) {
        platform::show_operation_error(window_, core::tr(L"The items could not be renamed."),
                                       core::file_name_error_message(plan.error));
        return;
    }

    const std::wstring folder = path_for(pane);
    std::size_t renamed = 0;
    std::wstring selected_name;
    std::wstring first_error;
    std::vector<std::pair<std::wstring, std::wstring>> applied;
    applied.reserve(plan.items.size());
    std::vector<std::pair<std::wstring, std::wstring>> renamed_paths;
    renamed_paths.reserve(plan.items.size());
    for (const core::BatchRenameItem& item : plan.items) {
        if (item.old_name == anchor_name) {
            selected_name = item.new_name;
        }
        if (item.old_name == item.new_name) {
            continue;
        }
        std::wstring error;
        if (platform::rename_item(core::join_path(folder, item.old_name), item.new_name,
                                  error)) {
            ++renamed;
            applied.emplace_back(item.old_name, item.new_name);
            renamed_paths.emplace_back(core::join_path(folder, item.old_name),
                                       core::join_path(folder, item.new_name));
        } else if (first_error.empty()) {
            first_error = std::move(error);
        }
    }

    if (!renamed_paths.empty()) {
        remap_renamed_paths(renamed_paths);
    }
    if (!applied.empty()) {
        rename_history_.Push({ folder, std::move(applied) });
    }

    if (!selected_name.empty()) {
        if (pane == Pane::Secondary) {
            secondary_pending_select_name_ = std::move(selected_name);
        } else {
            pending_select_name_ = std::move(selected_name);
        }
    }
    refresh_pane(pane);

    if (!first_error.empty()) {
        platform::show_operation_error(window_, core::tr(L"Some items could not be renamed."),
                                       first_error);
    }
    if (renamed == plan.items.size()) {
        show_status_message(core::count_message(
            renamed, L"1 item renamed. Ctrl+Z to undo.", L"{} items renamed. Ctrl+Z to undo."));
    } else if (renamed > 0) {
        show_status_message(core::tr(L"Renamed {} of {} items. Ctrl+Z to undo.",
                                     { std::to_wstring(renamed),
                                       std::to_wstring(plan.items.size()) }));
    } else if (!first_error.empty()) {
        show_status_message(core::tr(L"No items were renamed."));
    }
}

void MainWindow::undo_rename() {
    close_quick_look();
    const core::RenameRecord* record = rename_history_.UndoRecord();
    if (record == nullptr) {
        show_status_message(core::tr(L"Nothing to undo."));
        return;
    }

    const core::RenameRecord snapshot = *record;
    std::wstring error;
    if (!apply_rename_record(snapshot, true, error)) {
        rename_history_.DiscardUndo();
        refresh_after_rename_record(snapshot.folder, {});
        platform::show_operation_error(window_, core::tr(L"The rename could not be undone."), error);
        return;
    }

    std::vector<std::pair<std::wstring, std::wstring>> renamed_paths;
    renamed_paths.reserve(snapshot.items.size());
    for (const auto& [old_name, new_name] : snapshot.items) {
        if (old_name != new_name) {
            renamed_paths.emplace_back(core::join_path(snapshot.folder, new_name),
                                       core::join_path(snapshot.folder, old_name));
        }
    }
    remap_renamed_paths(renamed_paths);
    rename_history_.CommitUndo();
    refresh_after_rename_record(snapshot.folder, snapshot.items.front().first);
    show_status_message(
        snapshot.items.size() == 1
            ? core::tr(L"Undid the rename.")
            : core::tr(L"Undid the rename of {}.",
                       { core::format_item_count(snapshot.items.size()) }));
}

void MainWindow::redo_rename() {
    close_quick_look();
    const core::RenameRecord* record = rename_history_.RedoRecord();
    if (record == nullptr) {
        show_status_message(core::tr(L"Nothing to redo."));
        return;
    }

    const core::RenameRecord snapshot = *record;
    std::wstring error;
    if (!apply_rename_record(snapshot, false, error)) {
        rename_history_.DiscardRedo();
        refresh_after_rename_record(snapshot.folder, {});
        platform::show_operation_error(window_, core::tr(L"The rename could not be redone."), error);
        return;
    }

    std::vector<std::pair<std::wstring, std::wstring>> renamed_paths;
    renamed_paths.reserve(snapshot.items.size());
    for (const auto& [old_name, new_name] : snapshot.items) {
        if (old_name != new_name) {
            renamed_paths.emplace_back(core::join_path(snapshot.folder, old_name),
                                       core::join_path(snapshot.folder, new_name));
        }
    }
    remap_renamed_paths(renamed_paths);
    rename_history_.CommitRedo();
    refresh_after_rename_record(snapshot.folder, snapshot.items.front().second);
    show_status_message(
        snapshot.items.size() == 1
            ? core::tr(L"Redid the rename.")
            : core::tr(L"Redid the rename of {}.",
                       { core::format_item_count(snapshot.items.size()) }));
}

bool MainWindow::apply_rename_record(const core::RenameRecord& record, bool undo,
                                     std::wstring& error) {
    struct PendingRename {
        std::wstring source;
        std::wstring target;
    };

    std::vector<PendingRename> pending;
    pending.reserve(record.items.size());
    for (const auto& [old_name, new_name] : record.items) {
        if (old_name == new_name) {
            continue;
        }
        const std::wstring& source_name = undo ? new_name : old_name;
        const std::wstring& target_name = undo ? old_name : new_name;
        const std::wstring source = core::join_path(record.folder, source_name);
        if (GetFileAttributesW(core::to_extended_path(source).c_str()) ==
            INVALID_FILE_ATTRIBUTES) {
            error = core::tr(L"\"{}\" is no longer there.", { source_name });
            return false;
        }
        const std::wstring target = core::join_path(record.folder, target_name);
        // Windows resolves names case-insensitively, so a rename that only
        // changes case finds its own file at the target path. That is a valid
        // rename, not a collision; anything else that exists is rejected.
        if (!core::paths_equal(source, target) &&
            GetFileAttributesW(core::to_extended_path(target).c_str()) !=
                INVALID_FILE_ATTRIBUTES) {
            error = core::tr(L"\"{}\" already exists.", { target_name });
            return false;
        }
        pending.push_back({ source_name, target_name });
    }

    for (const PendingRename& item : pending) {
        std::wstring item_error;
        if (!platform::rename_item(core::join_path(record.folder, item.source), item.target,
                                   item_error)) {
            error = std::move(item_error);
            return false;
        }
    }
    return true;
}

void MainWindow::refresh_after_rename_record(const std::wstring& folder,
                                             const std::wstring& select_name) {
    bool refreshed = false;
    if (core::paths_equal(current_path_, folder)) {
        if (!select_name.empty()) {
            pending_select_name_ = select_name;
        }
        refresh_pane(Pane::Primary);
        refreshed = true;
    }
    if (split_visible_ && core::paths_equal(secondary_path_, folder)) {
        if (!select_name.empty()) {
            secondary_pending_select_name_ = select_name;
        }
        refresh_pane(Pane::Secondary);
        refreshed = true;
    }
    for (std::size_t index = 0; index < tabs_.size(); ++index) {
        if (index == active_tab_) {
            continue;
        }
        if (core::paths_equal(tabs_[index].path, folder)) {
            tabs_[index].view.listing.reset();
            tabs_[index].view.error.clear();
            refreshed = true;
        }
    }
    if (!refreshed) {
        invalidate_all();
    }
}

void MainWindow::remap_renamed_paths(
    const std::vector<std::pair<std::wstring, std::wstring>>& renames, bool origin) {
    if (renames.empty()) {
        return;
    }

    bool changed = false;
    const auto remap_value = [&](std::wstring& value) {
        bool value_changed = false;
        for (const auto& [old_path, new_path] : renames) {
            std::wstring updated = core::remap_path(value, old_path, new_path);
            if (updated != value) {
                value = std::move(updated);
                value_changed = true;
            }
        }
        changed = changed || value_changed;
        return value_changed;
    };
    const auto remap_history = [&](core::NavigationHistory& history) {
        bool history_changed = false;
        for (const auto& [old_path, new_path] : renames) {
            if (history.RemapPaths(old_path, new_path)) {
                history_changed = true;
            }
        }
        changed = changed || history_changed;
        return history_changed;
    };

    // A preview of a file below the renamed folder would keep reading from a
    // path that no longer exists, so close it before the paths are rewritten.
    const std::wstring preview_path = quick_look_.path();
    for (const auto& [old_path, new_path] : renames) {
        if (!preview_path.empty() &&
            (core::paths_equal(preview_path, old_path) ||
             core::path_is_within(preview_path, old_path))) {
            close_quick_look();
            break;
        }
    }

    bool active_changed = false;
    if (!current_path_.empty()) {
        std::wstring updated = current_path_;
        remap_value(updated);
        if (updated != current_path_) {
            current_path_ = std::move(updated);
            active_changed = true;
        }
    }

    for (std::size_t index = 0; index < tabs_.size(); ++index) {
        TabState& tab = tabs_[index];
        const bool path_changed = remap_value(tab.path);
        remap_value(tab.search_root);
        remap_history(tab.history);
        if (index == active_tab_) {
            active_changed = active_changed || path_changed;
            continue;
        }
        if (path_changed) {
            // The folder moved, so the stored snapshot still names the old
            // location. Reload the listing when the tab is next activated.
            tab.view.listing.reset();
            tab.view.error.clear();
            tab.loading = false;
        }
    }
    remap_history(history_);

    bool secondary_changed = false;
    if (!secondary_path_.empty()) {
        std::wstring updated = secondary_path_;
        remap_value(updated);
        if (updated != secondary_path_) {
            secondary_path_ = std::move(updated);
            secondary_changed = true;
        }
    }
    remap_history(secondary_history_);

    for (ClosedTab& closed : closed_tabs_) {
        remap_value(closed.path);
        remap_history(closed.history);
    }

    for (const auto& [old_path, new_path] : renames) {
        rename_history_.RemapPaths(old_path, new_path);
    }

    bool favorites_changed = false;
    for (std::wstring& favorite : settings_.favorites) {
        if (remap_value(favorite)) {
            favorites_changed = true;
        }
    }
    for (core::FolderView& view : settings_.folder_views) {
        remap_value(view.path);
    }

    if (origin) {
        for (const auto& [old_path, new_path] : renames) {
            notify_other_windows_of_rename(window_, old_path, new_path);
        }
    }

    if (!changed) {
        return;
    }

    if (active_changed) {
        if (!tabs_.empty()) {
            tabs_[active_tab_].path = current_path_;
        }
        if (watcher_) {
            const bool in_archive = platform::locate_archive(current_path_).valid();
            watcher_->Watch(in_archive ? std::wstring{} : current_path_,
                            !in_archive && !tabs_.empty() &&
                                tabs_[active_tab_].search_active);
        }
        if (!tabs_.empty() && tabs_[active_tab_].search_active) {
            // A search belongs to the renamed folder, so restart it at the
            // new path instead of replacing the results with a folder
            // listing. An empty query means the search box is still waiting
            // for its first character; the watcher has already moved.
            if (tabs_[active_tab_].search_query.empty()) {
                update_toolbar();
            } else {
                start_search(tabs_[active_tab_].search_query);
            }
        } else {
            start_load(false);
        }
    }
    if (secondary_changed && split_visible_) {
        if (secondary_watcher_) {
            secondary_watcher_->Watch(platform::locate_archive(secondary_path_).valid()
                                          ? std::wstring{}
                                          : secondary_path_);
        }
        start_load_secondary(false);
    }
    if (favorites_changed) {
        initialize_sidebar();
    }
    update_tab_strip();
    update_toolbar();
    if (origin) {
        save_settings();
    }
    invalidate_all();
}

void MainWindow::on_file_operation_finished(WPARAM operation_id, LPARAM result) {
    std::wstring summary = core::tr(L"The operation finished.");
    const auto pending = active_operations_.find(static_cast<UINT_PTR>(operation_id));
    if (pending != active_operations_.end()) {
        summary = pending->second;
        active_operations_.erase(pending);
    }

    const HRESULT hr = static_cast<HRESULT>(result);
    const auto renamed_paths =
        renamed_operation_paths_.find(static_cast<UINT_PTR>(operation_id));
    const bool remap_after_rename = renamed_paths != renamed_operation_paths_.end() &&
                                    SUCCEEDED(hr);
    std::pair<std::wstring, std::wstring> applied_rename;
    if (renamed_paths != renamed_operation_paths_.end()) {
        applied_rename = std::move(renamed_paths->second);
        renamed_operation_paths_.erase(renamed_paths);
    }
    const auto moved_clipboard =
        move_clipboard_sequences_.find(static_cast<UINT_PTR>(operation_id));
    const bool clear_move_clipboard =
        moved_clipboard != move_clipboard_sequences_.end() && SUCCEEDED(hr) &&
        GetClipboardSequenceNumber() == moved_clipboard->second;
    if (moved_clipboard != move_clipboard_sequences_.end()) {
        move_clipboard_sequences_.erase(moved_clipboard);
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        show_status_message(core::tr(L"Operation cancelled."));
    } else if (FAILED(hr)) {
        platform::show_operation_error(window_, core::tr(L"The operation could not be completed."),
                                       platform::format_hresult(hr));
    } else {
        show_status_message(std::move(summary));
    }
    if (clear_move_clipboard) {
        platform::clear_file_clipboard(window_);
    }
    if (remap_after_rename) {
        remap_renamed_paths({ applied_rename });
    }
    refresh_pane(Pane::Primary);
    if (split_visible_) {
        refresh_pane(Pane::Secondary);
    }
}

void MainWindow::on_archive_edit_opened(WPARAM edit_id, LPARAM result) {
    const auto found = active_edits_.find(static_cast<UINT_PTR>(edit_id));
    const std::wstring name = found == active_edits_.end() ? std::wstring() : found->second;
    const HRESULT hr = static_cast<HRESULT>(result);
    if (FAILED(hr)) {
        if (found != active_edits_.end()) {
            active_edits_.erase(found);
        }
        platform::show_operation_error(window_, core::tr(L"The archived file could not be opened."),
                                       platform::format_hresult(hr));
        return;
    }

    show_status_message(core::tr(L"Editing \"{}\" from the archive. Changes are saved back.",
                                 { name }));
}

void MainWindow::on_archive_edit_saved(WPARAM edit_id, LPARAM result) {
    const auto found = active_edits_.find(static_cast<UINT_PTR>(edit_id));
    const std::wstring name = found == active_edits_.end() ? std::wstring() : found->second;
    const HRESULT hr = static_cast<HRESULT>(result);
    if (FAILED(hr)) {
        platform::show_operation_error(window_, core::tr(L"The archive could not be updated."),
                                       platform::format_hresult(hr));
        return;
    }

    show_status_message(core::tr(L"Saved \"{}\" into the archive.", { name }));
    refresh_pane(Pane::Primary);
    if (split_visible_) {
        refresh_pane(Pane::Secondary);
    }
}

void MainWindow::open_entry(Pane pane, const core::FileEntry& entry) {
    if (!split_visible_) {
        pane = Pane::Primary;
    }
    set_focused_pane(pane);
    const std::wstring folder = path_for(pane);
    const std::wstring path = entry_full_path(folder, entry);
    if (entry.is_directory || is_zip_file(entry.name)) {
        if (pane == Pane::Secondary) {
            navigate_secondary_to(path, true);
        } else {
            navigate_primary_to(std::move(path), true);
        }
        return;
    }
    const platform::ArchiveLocation location = platform::locate_archive(path);
    if (location.valid() && !location.internal.empty()) {
        const UINT_PTR edit_id = next_operation_id_++;
        std::wstring error;
        if (!platform::open_archive_entry_for_edit(window_, path, edit_id, error)) {
            platform::show_operation_error(
                window_, core::tr(L"The archived file could not be opened."), error);
            return;
        }
        active_edits_[edit_id] = entry.name;
        show_status_message(core::tr(L"Opening \"{}\" for editing…", { entry.name }));
        return;
    }
    if (!platform::shell_open(path)) {
        show_status_message(core::tr(L"Windows could not open \"{}\".", { entry.name }));
    }
}

void MainWindow::sort_by(Pane pane, core::SortKey key) {
    const core::DirectoryListing* listing = list_for(pane).listing();
    const bool same_key = listing != nullptr && listing->sort.key == key;
    sort_.key = key;
    sort_.ascending = same_key ? !listing->sort.ascending : true;
    apply_sort_to_all();
}

void MainWindow::apply_sort_to_all() {
    apply_sort_change(Pane::Primary);
    if (split_visible_) {
        apply_sort_change(Pane::Secondary);
    }
}

void MainWindow::apply_sort_change(Pane pane) {
    settings_.sort = sort_;
    save_settings();

    if (pane == Pane::Primary && !tabs_.empty() && tabs_[active_tab_].search_active) {
        start_search(tabs_[active_tab_].search_query);
        return;
    }

    if (loading_for(pane)) {
        if (pane == Pane::Secondary) {
            start_load_secondary(true);
        } else {
            start_load(true);
        }
        return;
    }

    ui::FileListView& list = list_for(pane);
    const auto listing = list.listing_shared();
    services::DirectoryLoader* loader =
        pane == Pane::Secondary ? secondary_loader_.get() : active_loader();
    if (listing && loader) {
        if (pane == Pane::Secondary) {
            secondary_token_ = loader->Sort(listing, sort_);
        } else {
            tabs_[active_tab_].token = loader->Sort(listing, sort_);
        }
        invalidate_all();
        return;
    }
    if (pane == Pane::Secondary) {
        start_load_secondary(false);
    } else {
        start_load(false);
    }
}

void MainWindow::apply_filter(Pane pane, std::wstring filter) {
    if (pane == Pane::Primary && !tabs_.empty() && tabs_[active_tab_].search_active) {
        TabState& tab = tabs_[active_tab_];
        tab.search_query = std::move(filter);
        if (tab.search_query.find_first_not_of(L" \t\r\n") == std::wstring::npos) {
            end_search(true);
            return;
        }
        file_list_.SetFilter({});
        KillTimer(window_, kSearchTimerId);
        SetTimer(window_, kSearchTimerId, kSearchDebounceMs, nullptr);
        update_toolbar();
        invalidate_status();
        invalidate_all();
        return;
    }
    list_for(pane).SetFilter(std::move(filter));
    update_toolbar();
    invalidate_status();
    invalidate_all();
}

void MainWindow::begin_search() {
    if (tabs_.empty() || current_path_.empty()) {
        return;
    }
    if (active_pane_ != Pane::Primary) {
        set_focused_pane(Pane::Primary);
    }
    TabState& tab = tabs_[active_tab_];
    if (!tab.search_active) {
        const std::wstring seed(file_list_.filter());
        tab.search_active = true;
        tab.search_running = false;
        tab.search_query = seed;
        tab.search_root = current_path_;
        file_list_.SetFilter({});
        if (seed.empty()) {
            const bool in_archive = platform::locate_archive(current_path_).valid();
            file_list_.SetEmptyMessage(
                core::tr(L"Type to search"),
                in_archive ? core::tr(L"Search this archive by name.")
                           : core::tr(L"Search this folder and its subfolders by name."));
        }
        update_toolbar();
        if (!seed.empty()) {
            start_search(seed);
        }
    }
    toolbar_.FocusFilter();
    set_focus_area(FocusArea::Path);
    invalidate_all();
}

void MainWindow::end_search(bool reload) {
    if (tabs_.empty()) {
        return;
    }
    TabState& tab = tabs_[active_tab_];
    if (!tab.search_active) {
        return;
    }
    if (toolbar_.IsFiltering()) {
        toolbar_.CommitFilterEditing();
        toolbar_.SetCaretVisible(false);
    }
    tab.search_active = false;
    tab.search_running = false;
    tab.search_query.clear();
    tab.search_root.clear();
    KillTimer(window_, kSearchTimerId);
    file_list_.SetFilter({});
    file_list_.SetEmptyMessage({}, {});
    file_list_.SetLoading(false);
    update_toolbar();
    if (reload && !current_path_.empty()) {
        start_load(false);
    }
    invalidate_status();
    invalidate_all();
}

void MainWindow::start_search(std::wstring query) {
    if (tabs_.empty()) {
        return;
    }
    TabState& tab = tabs_[active_tab_];
    if (!tab.search_active || !tab.loader) {
        return;
    }
    KillTimer(window_, kSearchTimerId);
    tab.search_query = std::move(query);
    if (tab.search_query.find_first_not_of(L" \t\r\n") == std::wstring::npos) {
        end_search(true);
        return;
    }
    tab.search_root = current_path_;
    if (watcher_) {
        const bool in_archive = platform::locate_archive(tab.search_root).valid();
        watcher_->Watch(in_archive ? std::wstring{} : tab.search_root, !in_archive);
    }
    tab.search_running = true;
    file_list_.SetEmptyMessage({}, {});
    file_list_.SetLoading(true);
    loading_ = true;
    tab.loading = true;
    tab.token =
        tab.loader->Search(tab.search_root, tab.search_query,
                           core::EnumerationOptions{ settings_.show_hidden, settings_.show_system },
                           sort_, settings_.search_contents);
    update_toolbar();
    invalidate_status();
    invalidate_all();
}

void MainWindow::show_popup(std::vector<ui::MenuItem> items, D2D1_POINT_2F anchor,
                            bool align_right, std::wstring heading, std::wstring footer) {
    hide_tooltip();
    for (ui::MenuItem& item : items) {
        item.checkable = is_toggle_command(item.id);
    }
    popup_.Show(renderer_, std::move(items), anchor, align_right, std::move(heading),
                std::move(footer));
    sync_popup_accessibility();
}

void MainWindow::sync_popup_accessibility() {
    const bool visible = popup_.visible();
    if (!visible && !accessibility_menu_open_) {
        return;
    }
    accessibility_menu_open_ = visible;
    if (accessibility_ != nullptr) {
        accessibility_->Invalidate();
    }
}

void MainWindow::show_settings_menu() {
    using ui::Icon;
    using ui::MenuItem;

    std::vector<MenuItem> items;
    items.push_back({ kCommandThemeSystem, core::tr(L"Use system theme"), L"Auto", Icon::None,
                      settings_.theme == core::ThemeMode::System, true, false, false, false });
    items.push_back({ kCommandThemeLight, core::tr(L"Light theme"), L"", Icon::None,
                      settings_.theme == core::ThemeMode::Light, true, false, false, false });
    items.push_back({ kCommandThemeDark, core::tr(L"Dark theme"), L"", Icon::None,
                      settings_.theme == core::ThemeMode::Dark, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ 0, core::tr(L"CONTENT"), L"", Icon::None, false, true, false, true, false });
    items.push_back({ kCommandToggleHidden, core::tr(L"Show hidden items"), L"", Icon::None,
                      settings_.show_hidden, true, false, false, false });
    items.push_back({ kCommandToggleSystem, core::tr(L"Show protected system items"), L"",
                      Icon::None, settings_.show_system, true, false, false, false });
    items.push_back({ kCommandToggleTypeColumn, core::tr(L"Show type column"), L"",
                      Icon::None, settings_.show_type_column, true, false, false, false });
    items.push_back({ kCommandToggleDateColumn, core::tr(L"Show date column"), L"",
                      Icon::None, settings_.show_date_column, true, false, false, false });
    items.push_back({ kCommandToggleSizeColumn, core::tr(L"Show size column"), L"",
                      Icon::None, settings_.show_size_column, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ 0, core::tr(L"SORTING"), L"", Icon::None, false, true, false, true, false });
    items.push_back({ kCommandSortName, core::tr(L"Sort by name"), L"", Icon::None,
                      sort_.key == core::SortKey::Name, true, false, false, false });
    items.push_back({ kCommandSortType, core::tr(L"Sort by type"), L"", Icon::None,
                      sort_.key == core::SortKey::Type, true, false, false, false });
    items.push_back({ kCommandSortSize, core::tr(L"Sort by size"), L"", Icon::None,
                      sort_.key == core::SortKey::Size, true, false, false, false });
    items.push_back({ kCommandSortDate, core::tr(L"Sort by date modified"), L"", Icon::None,
                      sort_.key == core::SortKey::DateModified, true, false, false, false });
    items.push_back({ kCommandSortDirection, core::tr(L"Descending order"), L"", Icon::None,
                      !sort_.ascending, true, false, false, false });
    items.push_back({ kCommandToggleFoldersFirst, core::tr(L"Folders before files"), L"",
                      Icon::None, sort_.folders_first, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ 0, core::tr(L"LAYOUT"), L"", Icon::None, false, true, false, true, false });
    items.push_back({ kCommandToggleSidebar, core::tr(L"Show sidebar"), L"Ctrl+B", Icon::None,
                      sidebar_visible_, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ 0, core::tr(L"LANGUAGE"), L"", Icon::None, false, true, false, true, false });
    items.push_back({ kCommandLanguageSystem, core::tr(L"System language"), L"", Icon::None,
                      settings_.language == core::Language::System, true, false, false, false });
    items.push_back({ kCommandLanguageEnglish, core::tr(L"English"), L"", Icon::None,
                      settings_.language == core::Language::English, true, false, false, false });
    items.push_back({ kCommandLanguageSpanish, L"Español", L"", Icon::None,
                      settings_.language == core::Language::Spanish, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandOpenSettingsFolder, core::tr(L"Open settings folder"), L"",
                      Icon::Gear, false, true, false, false, false });
    items.push_back({ kCommandOpenReleases, core::tr(L"Open releases page"), L"",
                      Icon::External, false, true, false, false, false });

    const D2D1_RECT_F toolbar_bounds = toolbar_.bounds();
    const D2D1_POINT_2F anchor =
        D2D1::Point2F(toolbar_bounds.right - 16.0f, toolbar_bounds.bottom + 6.0f);
    show_popup(std::move(items), anchor, true, core::tr(L"APPEARANCE"),
               core::tr(L"Unforgettable 0.2.0  \u00B7  native Windows"));
    context_entries_.clear();
    invalidate_all();
}

bool MainWindow::is_favorite(const std::wstring& path) const {
    if (path.empty()) {
        return false;
    }
    for (const std::wstring& favorite : settings_.favorites) {
        if (core::paths_equal(favorite, path)) {
            return true;
        }
    }
    return false;
}

void MainWindow::add_favorite(const std::wstring& path) {
    const std::wstring normalized = core::normalize_path(path);
    if (normalized.empty() || is_favorite(normalized)) {
        return;
    }
    settings_.favorites.push_back(normalized);
    if (settings_.favorites.size() > 32) {
        settings_.favorites.erase(settings_.favorites.begin());
    }
    save_settings();
    initialize_sidebar();
    show_status_message(core::tr(L"Added to favorites."));
    invalidate_all();
}

void MainWindow::remove_favorite(const std::wstring& path) {
    const auto removed = std::remove_if(
        settings_.favorites.begin(), settings_.favorites.end(),
        [&path](const std::wstring& favorite) { return core::paths_equal(favorite, path); });
    if (removed == settings_.favorites.end()) {
        return;
    }
    settings_.favorites.erase(removed, settings_.favorites.end());
    save_settings();
    initialize_sidebar();
    show_status_message(core::tr(L"Removed from favorites."));
    invalidate_all();
}

void MainWindow::show_sidebar_menu(const std::wstring& path, D2D1_POINT_2F anchor) {
    using ui::Icon;
    using ui::MenuItem;

    sidebar_context_path_ = path;
    std::vector<MenuItem> items;
    items.push_back({ kCommandSidebarOpen, core::tr(L"Open"), L"", Icon::Folder, false, true,
                      false, false, false });
    items.push_back({ kCommandSidebarOpenTab, core::tr(L"Open in new tab"), L"", Icon::External,
                      false, true, false, false, false });
    items.push_back({ kCommandSidebarNewWindow, core::tr(L"Open in new window"), L"",
                      Icon::External, false, true, false, false, false });
    items.push_back({ kCommandSidebarSplit, core::tr(L"Open in split view"), L"",
                      Icon::Split, false, true, false, false, false });
    if (!platform::locate_archive(path).valid()) {
        items.push_back({ kCommandSidebarPaste, core::tr(L"Paste"), L"", Icon::None, false,
                          IsClipboardFormatAvailable(CF_HDROP) != FALSE, false, false,
                          false });
    }
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    const bool favorite = is_favorite(path);
    items.push_back({ favorite ? kCommandSidebarUnfavorite : kCommandSidebarFavorite,
                      favorite ? core::tr(L"Remove from favorites")
                               : core::tr(L"Add to favorites"),
                      L"", Icon::Star, false, true, false, false, false });
    if (favorite) {
        std::size_t index = 0;
        for (; index < settings_.favorites.size(); ++index) {
            if (core::paths_equal(settings_.favorites[index], path)) {
                break;
            }
        }
        const bool can_move_up = index > 0;
        const bool can_move_down = index + 1 < settings_.favorites.size();
        items.push_back({ kCommandSidebarFavoriteUp, core::tr(L"Move up"), L"",
                          Icon::ChevronUp, false, can_move_up, false, false, false });
        items.push_back({ kCommandSidebarFavoriteDown, core::tr(L"Move down"), L"",
                          Icon::ChevronDown, false, can_move_down, false, false, false });
    }
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandSidebarReveal, core::tr(L"Show in Explorer"), L"",
                      Icon::External, false, true, false, false, false });
    items.push_back({ kCommandSidebarCopyPath, core::tr(L"Copy path"), L"", Icon::Copy, false,
                      true, false, false, false });
    items.push_back({ kCommandSidebarProperties, core::tr(L"Properties"), L"Alt+Enter",
                      Icon::Info, false, true, false, false, false });
    show_popup(std::move(items), anchor, false, tab_title(path), L"");
    invalidate_all();
}

void MainWindow::show_tab_menu(std::size_t index, D2D1_POINT_2F anchor) {
    using ui::Icon;
    using ui::MenuItem;

    if (index >= tabs_.size()) {
        return;
    }
    // The active tab's live path and view are only copied into its TabState
    // when the tab is stored, so menu actions must store it before reading
    // tab paths; otherwise they act on the folder the tab last left.
    store_active_tab();
    tab_menu_index_ = index;
    const bool has_others = tabs_.size() > 1;
    const bool has_right = index + 1 < tabs_.size();
    std::vector<MenuItem> items;
    items.push_back({ kCommandTabClose, core::tr(L"Close tab"), L"Ctrl+W", Icon::Close, false,
                      true, false, false, false });
    items.push_back({ kCommandTabCloseOthers, core::tr(L"Close other tabs"), L"", Icon::None,
                      false, has_others, false, false, false });
    items.push_back({ kCommandTabCloseRight, core::tr(L"Close tabs to the right"), L"",
                      Icon::None, false, has_right, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandTabReopen, core::tr(L"Reopen closed tab"), L"Ctrl+Shift+T",
                      Icon::Refresh, false, !closed_tabs_.empty(), false, false, false });
    items.push_back({ kCommandTabMoveLeft, core::tr(L"Move tab left"), L"Ctrl+Shift+Page Up",
                      Icon::None, false, index > 0, false, false, false });
    items.push_back({ kCommandTabMoveRight, core::tr(L"Move tab right"),
                      L"Ctrl+Shift+Page Down", Icon::None, false, has_right, false, false,
                      false });
    items.push_back({ kCommandTabDuplicate, core::tr(L"Duplicate tab"), L"", Icon::Copy, false,
                      true, false, false, false });
    items.push_back({ kCommandTabSplit, core::tr(L"Open in split view"), L"", Icon::Split,
                      false, true, false, false, false });
    items.push_back({ kCommandTabNewWindow, core::tr(L"Open in new window"), L"", Icon::External,
                      false, true, false, false, false });
    show_popup(std::move(items), anchor, false, tab_title(tabs_[index].path), L"");
    invalidate_all();
}

void MainWindow::show_network_menu(D2D1_POINT_2F anchor) {
    using ui::Icon;
    using ui::MenuItem;

    drain_network_results();
    std::vector<MenuItem> items;
    network_menu_paths_.clear();
    for (const platform::NetworkServer& server : network_servers_) {
        const int command = kCommandNetworkServerBase + static_cast<int>(network_menu_paths_.size());
        network_menu_paths_.push_back(server.remote_name);
        items.push_back({ command, server.display_name, server.remote_name, Icon::Network, false,
                          true, false, false, false });
    }
    if (items.empty()) {
        items.push_back({ 0, network_scan_running_ ? core::tr(L"Scanning the network\u2026")
                                                    : core::tr(L"No network servers found."),
                          L"", Icon::None, false, false, false, false, false });
    }
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandNetworkRefresh, core::tr(L"Refresh"), L"", Icon::Refresh, false, true,
                      false, false, false });
    show_popup(std::move(items), anchor, false, core::tr(L"NETWORK"), L"");
    invalidate_all();
}

void MainWindow::refresh_network_scan() {
    if (window_ == nullptr) {
        return;
    }
    if (network_scan_running_) {
        show_status_message(core::tr(L"Scanning the network\u2026"));
        return;
    }
    network_scan_running_ = true;
    network_servers_.clear();
    network_discovery_ = std::make_unique<services::NetworkDiscovery>(window_, kNetworkMessage);
    initialize_sidebar();
    show_status_message(core::tr(L"Scanning the network\u2026"));
    invalidate_all();
}

bool MainWindow::drain_network_results() {
    if (!network_discovery_) {
        return false;
    }
    std::vector<platform::NetworkServer> servers;
    if (!network_discovery_->TryTake(servers)) {
        return false;
    }
    network_scan_running_ = false;
    network_servers_ = std::move(servers);
    if (initialized_) {
        initialize_sidebar();
    }
    return true;
}

void MainWindow::open_context_menu_from_keyboard() {
    const Pane pane = focused_pane();
    ui::FileListView& list = list_for(pane);
    context_pane_ = pane;
    context_base_path_ = path_for(pane);
    context_entries_ = list.selected_entries();

    D2D1_POINT_2F anchor = D2D1::Point2F(list.bounds().left + 96.0f,
                                         list.bounds().top + ui::kListHeaderHeight + 24.0f);
    if (const std::optional<std::size_t> row = list.focused_row()) {
        const D2D1_RECT_F rect = list.row_rect(*row);
        anchor = D2D1::Point2F(rect.left + 48.0f, rect.top + 20.0f);
    }
    if (context_entries_.empty()) {
        show_background_menu(pane, anchor);
    } else {
        show_context_menu(anchor);
    }
    invalidate_all();
}

void MainWindow::show_context_menu(D2D1_POINT_2F anchor) {
    using ui::Icon;
    using ui::MenuItem;

    if (context_entries_.empty()) {
        return;
    }

    const bool single = context_entries_.size() == 1;
    const bool in_archive = platform::locate_archive(context_base_path_).valid();
    const bool searching = search_active_for(context_pane_);
    context_open_parent_.clear();
    context_open_name_.clear();
    std::vector<MenuItem> items;
    std::wstring heading;

    if (single) {
        const core::FileEntry& entry = *context_entries_.front();
        heading = entry.name;
        const bool zip = !entry.is_directory && is_zip_file(entry.name);
        const bool container = entry.is_directory || zip;

        items.push_back({ kCommandContextOpen,
                          entry.is_directory ? core::tr(L"Open folder")
                                             : (zip ? core::tr(L"Open archive") : core::tr(L"Open file")),
                          L"Enter", container ? Icon::Folder : Icon::File, false, true, false,
                          false, false });
        if (!container || entry.is_directory) {
            items.push_back({ kCommandContextQuickLook, core::tr(L"Quick Look"), L"Space", Icon::Info,
                              false, true, false, false, false });
        }
        if (searching && entry.name.find(L'\\') != std::wstring::npos) {
            const std::wstring full = core::join_path(context_base_path_, entry.name);
            context_open_parent_ = core::parent_path(full);
            context_open_name_ = core::file_name(full);
            items.push_back({ kCommandContextOpenParent, core::tr(L"Open containing folder"), L"",
                              Icon::Folder, false, !context_open_parent_.empty(), false, false,
                              false });
        }
        if (container) {
            items.push_back({ kCommandContextOpenTab, core::tr(L"Open in new tab"), L"Middle-click",
                              Icon::External, false, true, false, false, false });
            items.push_back({ kCommandContextOpenSplit, core::tr(L"Open in split view"), L"",
                              Icon::Split, false, true, false, false, false });
            if (!in_archive) {
                items.push_back({ kCommandContextOpenWindow, core::tr(L"Open in new window"), L"",
                                  Icon::External, false, true, false, false, false });
                if (entry.is_directory) {
                    items.push_back({ kCommandContextTerminal, core::tr(L"Open in Terminal"), L"",
                                      Icon::External, false, true, false, false, false });
                }
            }
        } else if (!in_archive) {
            items.push_back({ kCommandContextOpenWith, core::tr(L"Open with\u2026"), L"", Icon::External,
                              false, true, false, false, false });
        }
        if (entry.is_directory && !in_archive && !searching) {
            items.push_back({ kCommandContextPasteInto, core::tr(L"Paste"), L"", Icon::None,
                              false, IsClipboardFormatAvailable(CF_HDROP) != FALSE, false,
                              false, false });
        }

        if (in_archive) {
            items.push_back({ kCommandContextExtractItems, core::tr(L"Extract next to archive"), L"",
                              Icon::Folder, false, true, false, false, false });
            items.push_back({ kCommandContextExtractItemsTo, core::tr(L"Extract to…"), L"",
                              Icon::Folder, false, true, false, false, false });
            if (!searching) {
                items.push_back({ kCommandContextCompress, core::tr(L"Compress to ZIP"), L"",
                                  Icon::Folder, false, true, false, false, false });
            }
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextRename, core::tr(L"Rename"), L"F2", Icon::Pencil,
                              false, !searching, false, false, false });
            items.push_back({ kCommandContextDelete, core::tr(L"Delete from archive"), L"Del",
                              Icon::None, false, true, false, false, true });
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextCopyPath, core::tr(L"Copy path"), L"Ctrl+Shift+C", Icon::Copy,
                              false, true, false, false, false });
        } else {
            if (zip) {
                items.push_back({ kCommandContextExtract, core::tr(L"Extract here"), L"", Icon::Folder,
                                  false, true, false, false, false });
                items.push_back({ kCommandContextExtractTo, core::tr(L"Extract to…"), L"",
                                  Icon::Folder, false, true, false, false, false });
            }
            items.push_back({ kCommandContextReveal, core::tr(L"Show in Explorer"), L"", Icon::External,
                              false, true, false, false, false });
            if (entry.is_directory) {
                const bool favorite =
                    is_favorite(core::join_path(context_base_path_, entry.name));
                items.push_back({ favorite ? kCommandContextUnfavorite : kCommandContextFavorite,
                                  favorite ? core::tr(L"Remove from favorites") : core::tr(L"Add to favorites"), L"",
                                  Icon::Star, false, true, false, false, false });
            }
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextCut, core::tr(L"Cut"), L"Ctrl+X", Icon::None, false, true,
                              false, false, false });
            items.push_back({ kCommandContextCopy, core::tr(L"Copy"), L"Ctrl+C", Icon::Copy, false, true,
                              false, false, false });
            items.push_back({ kCommandContextCopyTo, core::tr(L"Copy to…"), L"", Icon::Folder,
                              false, true, false, false, false });
            items.push_back({ kCommandContextMoveTo, core::tr(L"Move to…"), L"", Icon::Folder,
                              false, true, false, false, false });
            items.push_back({ kCommandContextRename, core::tr(L"Rename"), L"F2", Icon::Pencil, false,
                              !searching || single, false, false, false });
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextDelete, core::tr(L"Delete"), L"Del", Icon::None, false, true,
                              false, false, true });
            items.push_back({ kCommandContextDeletePermanent, core::tr(L"Delete permanently"), L"Shift+Del",
                              Icon::None, false, true, false, false, true });
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextShortcut, core::tr(L"Create shortcut"), L"", Icon::External,
                              false, true, false, false, false });
            items.push_back({ kCommandContextCompress, core::tr(L"Compress to ZIP"), L"",
                              Icon::Folder, false, !searching, false, false, false });
            items.push_back({ kCommandContextCopyPath, core::tr(L"Copy path"), L"Ctrl+Shift+C", Icon::Copy,
                              false, true, false, false, false });
            if (!in_archive) {
                items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
                items.push_back({ kCommandContextProperties, core::tr(L"Properties"),
                                  L"Alt+Enter", Icon::Info, false, true, false, false, false });
            }
        }
    } else {
        heading = core::format_item_count(context_entries_.size());
        items.push_back({ kCommandContextQuickLook, core::tr(L"Quick Look"), L"Space", Icon::Info,
                          false, true, false, false, false });
        items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
        if (in_archive) {
            items.push_back({ kCommandContextExtractItems, core::tr(L"Extract next to archive"), L"",
                              Icon::Folder, false, true, false, false, false });
            items.push_back({ kCommandContextExtractItemsTo, core::tr(L"Extract to…"), L"",
                              Icon::Folder, false, true, false, false, false });
            if (!searching) {
                items.push_back({ kCommandContextCompress, core::tr(L"Compress to ZIP"), L"",
                                  Icon::Folder, false, true, false, false, false });
            }
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextDelete, core::tr(L"Delete from archive"), L"Del",
                              Icon::None, false, true, false, false, true });
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
        } else {
            items.push_back({ kCommandContextCut, core::tr(L"Cut"), L"Ctrl+X", Icon::None, false, true,
                              false, false, false });
            items.push_back({ kCommandContextCopy, core::tr(L"Copy"), L"Ctrl+C", Icon::Copy, false, true,
                              false, false, false });
            items.push_back({ kCommandContextCopyTo, core::tr(L"Copy to…"), L"", Icon::Folder,
                              false, true, false, false, false });
            items.push_back({ kCommandContextMoveTo, core::tr(L"Move to…"), L"", Icon::Folder,
                              false, true, false, false, false });
            items.push_back({ kCommandContextRename, core::tr(L"Batch rename\u2026"), L"F2", Icon::Pencil,
                              false, !searching, false, false, false });
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextDelete, core::tr(L"Delete"), L"Del", Icon::None, false, true,
                              false, false, true });
            items.push_back({ kCommandContextDeletePermanent, core::tr(L"Delete permanently"), L"Shift+Del",
                              Icon::None, false, true, false, false, true });
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
        }
        if (!in_archive) {
            items.push_back({ kCommandContextCompress, core::tr(L"Compress to ZIP"), L"",
                              Icon::Folder, false, !searching, false, false, false });
        }
        items.push_back({ kCommandContextCopyPath, core::tr(L"Copy paths"), L"Ctrl+Shift+C", Icon::Copy,
                          false, true, false, false, false });
        if (!in_archive) {
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
            items.push_back({ kCommandContextProperties, core::tr(L"Properties"), L"Alt+Enter",
                              Icon::Info, false, true, false, false, false });
        }
    }

    show_popup(std::move(items), anchor, false, heading, L"");
    invalidate_all();
}

void MainWindow::show_background_menu(Pane pane, D2D1_POINT_2F anchor) {
    using ui::Icon;
    using ui::MenuItem;

    context_pane_ = pane;
    context_base_path_ = path_for(pane);
    list_for(pane).ClearSelection();
    context_entries_.clear();
    std::vector<MenuItem> items;

    if (platform::locate_archive(context_base_path_).valid()) {
        if (!search_active_for(pane)) {
            items.push_back({ kCommandBackgroundPaste, core::tr(L"Paste"), L"Ctrl+V", Icon::None,
                              false, IsClipboardFormatAvailable(CF_HDROP) != FALSE, false, false,
                              false });
        }
        items.push_back({ kCommandBackgroundExtractAll, core::tr(L"Extract all"), L"", Icon::Folder, false,
                          true, false, false, false });
        items.push_back({ kCommandBackgroundExtractAllTo, core::tr(L"Extract all to…"), L"",
                          Icon::Folder, false, true, false, false, false });
        items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
        items.push_back({ kCommandBackgroundRefresh, core::tr(L"Refresh"), L"F5", Icon::Refresh, false,
                          true, false, false, false });
        if (!search_active_for(pane)) {
            items.push_back({ kCommandBackgroundNewFolder, core::tr(L"New folder"),
                              L"Ctrl+Shift+N", Icon::Folder, false, true, false, false, false });
            items.push_back({ kCommandBackgroundNewTextFile, core::tr(L"New text file"), L"",
                              Icon::File, false, true, false, false, false });
            items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
        }
        if (pane == Pane::Primary) {
            items.push_back(
                search_active_for(pane)
                    ? MenuItem{ kCommandBackgroundExitSearch, core::tr(L"Exit search"), L"Esc",
                                Icon::Search, false, true, false, false, false }
                    : MenuItem{ kCommandBackgroundSearch, core::tr(L"Search this archive"),
                                L"Ctrl+Shift+F", Icon::Search, false, true, false, false, false });
            items.push_back({ kCommandBackgroundSearchContents, core::tr(L"Search file contents"), L"",
                              Icon::File, settings_.search_contents, true, false, false, false });
        }
        items.push_back({ kCommandBackgroundOpenTab, core::tr(L"Open in new tab"), L"", Icon::External,
                          false, true, false, false, false });
        items.push_back({ kCommandBackgroundNewWindow, core::tr(L"Open in new window"), L"Ctrl+N",
                          Icon::External, false, true, false, false, false });
        items.push_back({ kCommandBackgroundSplit,
                          split_visible_ ? core::tr(L"Close split view") : core::tr(L"Split view"), L"Ctrl+Shift+E",
                          Icon::Split, split_visible_, true, false, false, false });
        items.push_back({ kCommandToggleSidebar, core::tr(L"Show sidebar"), L"Ctrl+B",
                          Icon::None, sidebar_visible_, true, false, false, false });
        show_popup(std::move(items), anchor, false, core::tr(L"ARCHIVE"), context_base_path_);
        invalidate_all();
        return;
    }

    const bool can_paste = IsClipboardFormatAvailable(CF_HDROP) != FALSE;
    const bool searching = search_active_for(pane);
    if (rename_history_.CanUndo() || rename_history_.CanRedo()) {
        items.push_back({ kCommandBackgroundUndo, core::tr(L"Undo rename"), L"Ctrl+Z",
                          Icon::None, false, rename_history_.CanUndo(), false, false, false });
        items.push_back({ kCommandBackgroundRedo, core::tr(L"Redo rename"), L"Ctrl+Y",
                          Icon::None, false, rename_history_.CanRedo(), false, false, false });
        items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    }
    if (!searching) {
        items.push_back({ kCommandBackgroundNewFolder, core::tr(L"New folder"), L"Ctrl+Shift+N", Icon::Folder,
                          false, true, false, false, false });
        items.push_back({ kCommandBackgroundNewTextFile, core::tr(L"New text file"), L"", Icon::File, false,
                          true, false, false, false });
        items.push_back({ kCommandBackgroundPaste, core::tr(L"Paste"), L"Ctrl+V", Icon::None, false, can_paste,
                          false, false, false });
        items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    }
    items.push_back({ kCommandBackgroundRefresh, core::tr(L"Refresh"), L"F5", Icon::Refresh, false, true,
                      false, false, false });
    if (pane == Pane::Primary) {
        items.push_back(searching
                            ? MenuItem{ kCommandBackgroundExitSearch, core::tr(L"Exit search"), L"Esc",
                                        Icon::Search, false, true, false, false, false }
                            : MenuItem{ kCommandBackgroundSearch, core::tr(L"Search subfolders"),
                                        L"Ctrl+Shift+F", Icon::Search, false, true, false, false, false });
        items.push_back({ kCommandBackgroundSearchContents, core::tr(L"Search file contents"), L"",
                          Icon::File, settings_.search_contents, true, false, false, false });
    }
    items.push_back({ kCommandBackgroundOpenTab, core::tr(L"Open in new tab"), L"", Icon::External, false,
                      true, false, false, false });
    items.push_back({ kCommandBackgroundNewWindow, core::tr(L"Open in new window"), L"Ctrl+N",
                      Icon::External, false, true, false, false, false });
    items.push_back({ kCommandBackgroundSplit,
                      split_visible_ ? core::tr(L"Close split view") : core::tr(L"Split view"), L"Ctrl+Shift+E",
                      Icon::Split, split_visible_, true, false, false, false });
    items.push_back({ kCommandToggleSidebar, core::tr(L"Show sidebar"), L"Ctrl+B",
                      Icon::None, sidebar_visible_, true, false, false, false });
    items.push_back({ kCommandBackgroundReveal, core::tr(L"Show folder in Explorer"), L"", Icon::External,
                      false, true, false, false, false });
    items.push_back({ kCommandBackgroundTerminal, core::tr(L"Open in Terminal"), L"", Icon::External,
                      false, true, false, false, false });
    const bool favorite = is_favorite(context_base_path_);
    items.push_back({ favorite ? kCommandBackgroundUnfavorite : kCommandBackgroundFavorite,
                      favorite ? core::tr(L"Remove from favorites") : core::tr(L"Add current folder to favorites"),
                      L"", Icon::Star, false, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandBackgroundCopyPath, core::tr(L"Copy folder path"), L"", Icon::Copy, false,
                      true, false, false, false });
    items.push_back({ kCommandBackgroundProperties, core::tr(L"Properties"), L"Alt+Enter",
                      Icon::Info, false, true, false, false, false });

    show_popup(std::move(items), anchor, false,
               core::tr(searching ? L"SEARCH RESULTS" : L"FOLDER"), context_base_path_);
    invalidate_all();
}

void MainWindow::show_header_menu(Pane pane, D2D1_POINT_2F anchor) {
    using ui::Icon;
    using ui::MenuItem;

    context_pane_ = pane;
    context_base_path_ = path_for(pane);
    std::vector<MenuItem> items;
    items.push_back({ kCommandSortName, core::tr(L"Sort by name"), L"", Icon::None,
                      sort_.key == core::SortKey::Name, true, false, false, false });
    items.push_back({ kCommandSortType, core::tr(L"Sort by type"), L"", Icon::None,
                      sort_.key == core::SortKey::Type, true, false, false, false });
    items.push_back({ kCommandSortSize, core::tr(L"Sort by size"), L"", Icon::None,
                      sort_.key == core::SortKey::Size, true, false, false, false });
    items.push_back({ kCommandSortDate, core::tr(L"Sort by date modified"), L"", Icon::None,
                      sort_.key == core::SortKey::DateModified, true, false, false, false });
    items.push_back({ kCommandSortDirection, core::tr(L"Descending order"), L"", Icon::None,
                      !sort_.ascending, true, false, false, false });
    items.push_back({ kCommandToggleFoldersFirst, core::tr(L"Folders before files"), L"",
                      Icon::None, sort_.folders_first, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandToggleTypeColumn, core::tr(L"Show type column"), L"",
                      Icon::None, settings_.show_type_column, true, false, false, false });
    items.push_back({ kCommandToggleDateColumn, core::tr(L"Show date column"), L"",
                      Icon::None, settings_.show_date_column, true, false, false, false });
    items.push_back({ kCommandToggleSizeColumn, core::tr(L"Show size column"), L"",
                      Icon::None, settings_.show_size_column, true, false, false, false });
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandResetColumnWidths, core::tr(L"Reset column widths"), L"",
                      Icon::None, false, true, false, false, false });
    show_popup(std::move(items), anchor, false, core::tr(L"SORT AND COLUMNS"),
               path_for(pane));
    invalidate_all();
}

void MainWindow::show_history_menu(Pane pane, bool forward, D2D1_POINT_2F anchor) {
    using ui::Icon;
    using ui::MenuItem;

    core::NavigationHistory& history = history_for(pane);
    const std::vector<std::wstring>& entries = history.Entries();
    const std::size_t current = history.Index();
    if (entries.empty()) {
        return;
    }

    constexpr std::size_t kMaximumHistoryRows = 20;
    context_pane_ = pane;
    history_menu_indices_.clear();
    if (forward) {
        for (std::size_t index = current + 1;
             index < entries.size() && history_menu_indices_.size() < kMaximumHistoryRows;
             ++index) {
            history_menu_indices_.push_back(index);
        }
    } else {
        for (std::size_t index = current;
             index > 0 && history_menu_indices_.size() < kMaximumHistoryRows; --index) {
            history_menu_indices_.push_back(index - 1);
        }
    }
    if (history_menu_indices_.empty()) {
        return;
    }

    std::vector<MenuItem> items;
    items.reserve(history_menu_indices_.size());
    for (std::size_t display = 0; display < history_menu_indices_.size(); ++display) {
        const std::size_t index = history_menu_indices_[display];
        items.push_back({ kCommandHistoryBase + static_cast<int>(display), entries[index],
                          L"", Icon::Folder, false, true, false, false, false });
    }
    show_popup(std::move(items), anchor, false,
               core::tr(forward ? L"FORWARD HISTORY" : L"BACK HISTORY"), path_for(pane));
    invalidate_all();
}

void MainWindow::show_hidden_crumbs_menu(D2D1_RECT_F crumb_rect) {
    using ui::Icon;
    using ui::MenuItem;

    const std::vector<ui::Toolbar::PathSegment>& crumbs = toolbar_.overflow_crumbs();
    if (crumbs.empty()) {
        return;
    }
    hidden_crumb_paths_.clear();
    std::vector<MenuItem> items;
    int command = kCommandHiddenCrumbBase;
    for (const ui::Toolbar::PathSegment& crumb : crumbs) {
        items.push_back({ command, crumb.label, L"", Icon::Folder, false, true, false, false,
                          false });
        hidden_crumb_paths_.push_back(crumb.path);
        ++command;
    }
    items.push_back({ 0, L"", L"", Icon::None, false, true, true, false, false });
    items.push_back({ kCommandEditAddress, core::tr(L"Edit address"), L"Ctrl+L", Icon::Pencil,
                      false, true, false, false, false });
    show_popup(std::move(items), D2D1::Point2F(crumb_rect.left, crumb_rect.bottom + 6.0f),
               false, core::tr(L"Go to"), {});
    invalidate_all();
}

void MainWindow::open_terminal(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    std::wstring executable = L"powershell.exe";
    wchar_t windows[MAX_PATH]{};
    const DWORD windows_length = GetEnvironmentVariableW(L"SystemRoot", windows, MAX_PATH);
    if (windows_length > 0 && windows_length < MAX_PATH) {
        const std::wstring candidate =
            std::wstring(windows, windows_length) +
            L"\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
            executable = candidate;
        }
    }

    // The path is passed as the working directory, never interpolated into
    // the command line, so folder names cannot change the command.
    std::wstring command_line = L"powershell.exe -NoLogo -NoExit";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const BOOL started =
        CreateProcessW(executable.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0,
                       nullptr, path.c_str(), &startup, &process);
    if (started == FALSE) {
        show_status_message(core::tr(L"Windows could not open a terminal here."));
        return;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

void MainWindow::handle_command(int command) {
    sync_popup_accessibility();
    if (command >= kCommandHiddenCrumbBase && command < kCommandEditAddress) {
        const std::size_t index = static_cast<std::size_t>(command - kCommandHiddenCrumbBase);
        if (index < hidden_crumb_paths_.size()) {
            const std::wstring path = hidden_crumb_paths_[index];
            hidden_crumb_paths_.clear();
            navigate_to(path, true);
        }
        return;
    }
    if (command == kCommandEditAddress) {
        hidden_crumb_paths_.clear();
        toolbar_.FocusPathForEditing();
        set_focus_area(FocusArea::Path);
        return;
    }
    if (command >= kCommandHistoryBase &&
        command < kCommandHistoryBase + static_cast<int>(history_menu_indices_.size())) {
        const std::size_t display = static_cast<std::size_t>(command - kCommandHistoryBase);
        const std::size_t index = history_menu_indices_[display];
        core::NavigationHistory& history = history_for(context_pane_);
        const bool jumped = history.JumpTo(index);
        const std::wstring path = jumped ? history.Current() : std::wstring{};
        history_menu_indices_.clear();
        if (jumped) {
            navigate_to(path, false);
        }
        return;
    }
    if (command >= kCommandNetworkServerBase &&
        command < kCommandNetworkServerBase + static_cast<int>(network_menu_paths_.size())) {
        const std::size_t index = static_cast<std::size_t>(command - kCommandNetworkServerBase);
        const std::wstring path = network_menu_paths_[index];
        network_menu_paths_.clear();
        navigate_to(path, true);
        return;
    }
    if (command == kCommandNetworkRefresh) {
        refresh_network_scan();
        return;
    }
    switch (command) {
    case kCommandThemeSystem:
        settings_.theme = core::ThemeMode::System;
        apply_theme();
        save_settings();
        break;
    case kCommandThemeLight:
        settings_.theme = core::ThemeMode::Light;
        apply_theme();
        save_settings();
        break;
    case kCommandThemeDark:
        settings_.theme = core::ThemeMode::Dark;
        apply_theme();
        save_settings();
        break;
    case kCommandToggleHidden:
        settings_.show_hidden = !settings_.show_hidden;
        save_settings();
        if (!tabs_.empty() && tabs_[active_tab_].search_active) {
            start_search(tabs_[active_tab_].search_query);
        } else {
            start_load(true);
        }
        if (split_visible_) {
            start_load_secondary(true);
        }
        break;
    case kCommandToggleSystem:
        settings_.show_system = !settings_.show_system;
        save_settings();
        if (!tabs_.empty() && tabs_[active_tab_].search_active) {
            start_search(tabs_[active_tab_].search_query);
        } else {
            start_load(true);
        }
        if (split_visible_) {
            start_load_secondary(true);
        }
        break;
    case kCommandSortName:
    case kCommandSortType:
    case kCommandSortSize:
    case kCommandSortDate: {
        const core::SortKey key =
            command == kCommandSortName   ? core::SortKey::Name
            : command == kCommandSortType ? core::SortKey::Type
            : command == kCommandSortSize ? core::SortKey::Size
                                          : core::SortKey::DateModified;
        if (sort_.key != key) {
            sort_.key = key;
            sort_.ascending = true;
            apply_sort_to_all();
        }
        break;
    }
    case kCommandSortDirection:
        sort_.ascending = !sort_.ascending;
        apply_sort_to_all();
        break;
    case kCommandToggleFoldersFirst:
        sort_.folders_first = !sort_.folders_first;
        apply_sort_to_all();
        break;
    case kCommandToggleTypeColumn:
    case kCommandToggleDateColumn:
    case kCommandToggleSizeColumn: {
        bool& flag = command == kCommandToggleTypeColumn
                         ? settings_.show_type_column
                         : (command == kCommandToggleDateColumn ? settings_.show_date_column
                                                                : settings_.show_size_column);
        flag = !flag;
        save_settings();
        file_list_.SetColumnVisibility(settings_.show_type_column, settings_.show_date_column,
                                       settings_.show_size_column);
        secondary_list_.SetColumnVisibility(settings_.show_type_column,
                                            settings_.show_date_column,
                                            settings_.show_size_column);
        notify_accessibility_structure(L"root");
        invalidate_all();
        break;
    }
    case kCommandResetColumnWidths:
        list_for(context_pane_).ResetColumnWidths();
        remember_folder_view(path_for(context_pane_), ui::FileListView::ColumnWidths{});
        break;
    case kCommandToggleSidebar:
        toggle_sidebar();
        break;
    case kCommandLanguageSystem:
    case kCommandLanguageEnglish:
    case kCommandLanguageSpanish: {
        const core::Language next = command == kCommandLanguageSystem
                                        ? core::Language::System
                                        : (command == kCommandLanguageEnglish
                                               ? core::Language::English
                                               : core::Language::Spanish);
        if (settings_.language != next) {
            settings_.language = next;
            core::set_language(next);
            save_settings();
            close_quick_look();
            file_list_.RefreshColumnHeaders();
            secondary_list_.RefreshColumnHeaders();
            places_ = platform::load_user_places();
            initialize_sidebar();
            notify_accessibility_structure(L"root");
            invalidate_all();
            show_status_message(core::tr(L"Language changed."));
        }
        break;
    }
    case kCommandOpenSettingsFolder: {
        save_settings();
        const std::filesystem::path settings_file(settings_path_);
        const std::wstring folder = settings_file.parent_path().wstring();
        if (!folder.empty() && !platform::shell_open(folder)) {
            show_status_message(core::tr(L"The settings folder could not be opened."));
        }
        break;
    }
    case kCommandOpenReleases:
        if (!platform::shell_open(kReleasesUrl)) {
            show_status_message(core::tr(L"The releases page could not be opened."));
        }
        break;
    case kCommandContextOpen:
        if (context_entries_.size() == 1) {
            open_entry(context_pane_, *context_entries_.front());
        }
        break;
    case kCommandContextQuickLook:
        open_quick_look();
        break;
    case kCommandContextOpenTab:
        if (context_entries_.size() == 1) {
            open_in_new_tab(
                entry_full_path(context_base_path_, *context_entries_.front()));
        }
        break;
    case kCommandContextOpenWindow:
        if (context_entries_.size() == 1) {
            open_new_window(
                entry_full_path(context_base_path_, *context_entries_.front()));
        }
        break;
    case kCommandContextTerminal:
        if (context_entries_.size() == 1) {
            open_terminal(
                entry_full_path(context_base_path_, *context_entries_.front()));
        }
        break;
    case kCommandContextOpenSplit:
        if (context_entries_.size() == 1) {
            const core::FileEntry& entry = *context_entries_.front();
            const bool container =
                entry.is_directory || is_zip_file(entry.name);
            if (container) {
                const std::wstring path = entry_full_path(context_base_path_, entry);
                open_in_split_view(path);
            }
        }
        break;
    case kCommandContextOpenWith:
        if (context_entries_.size() == 1) {
            platform::open_with(
                window_, entry_full_path(context_base_path_, *context_entries_.front()));
        }
        break;
    case kCommandContextPasteInto:
        if (context_entries_.size() == 1 &&
            context_entries_.front()->is_directory &&
            !platform::locate_archive(context_base_path_).valid()) {
            paste_clipboard_to(
                context_pane_,
                entry_full_path(context_base_path_, *context_entries_.front()));
        }
        break;
    case kCommandContextOpenParent:
        if (!context_open_parent_.empty()) {
            if (context_pane_ == Pane::Secondary) {
                navigate_secondary_to(context_open_parent_, true);
                secondary_pending_select_name_ = context_open_name_;
            } else {
                navigate_primary_to(context_open_parent_, true);
                pending_select_name_ = context_open_name_;
            }
        }
        break;
    case kCommandContextExtract:
        if (context_entries_.size() == 1) {
            extract_zip_entry(context_pane_, *context_entries_.front());
        }
        break;
    case kCommandContextExtractTo:
        if (context_entries_.size() == 1) {
            const std::wstring selected =
                entry_full_path(context_base_path_, *context_entries_.front());
            extract_archive_to_chosen_folder(selected, selected, context_pane_);
        }
        break;
    case kCommandContextExtractItems:
        extract_archive_selection(context_pane_);
        break;
    case kCommandContextExtractItemsTo:
        extract_archive_selection_to_chosen_folder(context_pane_);
        break;
    case kCommandContextCompress:
        compress_selection(context_pane_);
        break;
    case kCommandContextShortcut:
        if (context_entries_.size() == 1) {
            create_shortcut_for_entry(context_pane_, *context_entries_.front());
        }
        break;
    case kCommandContextReveal:
        if (context_entries_.size() == 1) {
            const std::wstring path =
                entry_full_path(context_base_path_, *context_entries_.front());
            if (!platform::reveal_in_explorer(path)) {
                show_status_message(core::tr(L"Explorer could not show this item."));
            }
        }
        break;
    case kCommandContextCut:
        copy_selection(context_pane_, true);
        break;
    case kCommandContextCopy:
        copy_selection(context_pane_, false);
        break;
    case kCommandContextCopyTo:
        copy_or_move_selection_to(context_pane_, false);
        break;
    case kCommandContextMoveTo:
        copy_or_move_selection_to(context_pane_, true);
        break;
    case kCommandContextRename:
        set_focused_pane(context_pane_);
        begin_rename();
        break;
    case kCommandContextDelete:
        delete_selection(context_pane_, false);
        break;
    case kCommandContextDeletePermanent:
        delete_selection(context_pane_, true);
        break;
    case kCommandContextCopyPath: {
        std::wstring text;
        for (const core::FileEntry* entry : context_entries_) {
            if (entry == nullptr) {
                continue;
            }
            if (!text.empty()) {
                text += L"\r\n";
            }
            text += entry_full_path(context_base_path_, *entry);
        }
        if (platform::set_clipboard_text(window_, text)) {
            show_status_message(context_entries_.size() == 1 ? core::tr(L"Path copied.")
                                                             : core::tr(L"Paths copied."));
        } else {
            show_status_message(core::tr(L"The path could not be copied."));
        }
        break;
    }
    case kCommandContextFavorite:
    case kCommandContextUnfavorite:
        if (!context_entries_.empty() && context_entries_.front()->is_directory) {
            const std::wstring path =
                entry_full_path(context_base_path_, *context_entries_.front());
            if (command == kCommandContextFavorite) {
                add_favorite(path);
            } else {
                remove_favorite(path);
            }
        }
        break;
    case kCommandContextProperties:
        if (!context_entries_.empty()) {
            std::vector<std::wstring> paths;
            paths.reserve(context_entries_.size());
            for (const core::FileEntry* entry : context_entries_) {
                paths.push_back(entry_full_path(context_base_path_, *entry));
            }
            if (!platform::show_properties(window_, paths)) {
                show_status_message(core::tr(L"Properties could not be opened."));
            }
        }
        break;
    case kCommandBackgroundRefresh:
        refresh_pane(context_pane_);
        break;
    case kCommandBackgroundUndo:
        undo_rename();
        break;
    case kCommandBackgroundRedo:
        redo_rename();
        break;
    case kCommandBackgroundTerminal:
        open_terminal(context_base_path_);
        break;
    case kCommandBackgroundSearch:
        begin_search();
        break;
    case kCommandBackgroundExitSearch:
        end_search(true);
        break;
    case kCommandBackgroundSearchContents:
        settings_.search_contents = !settings_.search_contents;
        save_settings();
        show_status_message(
            settings_.search_contents
                ? core::tr(L"Content search is on. Text files are scanned in full.")
                : core::tr(L"Content search is off. Names and paths are matched."));
        if (!tabs_.empty() && tabs_[active_tab_].search_active &&
            !tabs_[active_tab_].search_query.empty()) {
            start_search(tabs_[active_tab_].search_query);
        }
        break;
    case kCommandBackgroundNewFolder:
        create_folder(context_pane_);
        break;
    case kCommandBackgroundNewTextFile:
        create_text_file(context_pane_);
        break;
    case kCommandBackgroundPaste:
        paste_clipboard(context_pane_);
        break;
    case kCommandBackgroundExtractAll:
        extract_current_archive(context_pane_);
        break;
    case kCommandBackgroundExtractAllTo:
        if (const platform::ArchiveLocation location =
                platform::locate_archive(path_for(context_pane_));
            location.valid()) {
            extract_archive_to_chosen_folder(location.archive, path_for(context_pane_),
                                             context_pane_);
        }
        break;
    case kCommandBackgroundOpenTab:
        if (!context_base_path_.empty()) {
            open_in_new_tab(context_base_path_);
        }
        break;
    case kCommandBackgroundNewWindow:
        if (!context_base_path_.empty()) {
            open_new_window(context_base_path_);
        }
        break;
    case kCommandBackgroundSplit:
        toggle_split();
        break;
    case kCommandBackgroundReveal:
        if (!context_base_path_.empty() && !platform::reveal_in_explorer(context_base_path_)) {
            show_status_message(core::tr(L"Explorer could not open this folder."));
        }
        break;
    case kCommandBackgroundCopyPath:
        if (platform::set_clipboard_text(window_, context_base_path_)) {
            show_status_message(core::tr(L"Folder path copied."));
        } else {
            show_status_message(core::tr(L"The path could not be copied."));
        }
        break;
    case kCommandBackgroundProperties:
        if (!context_base_path_.empty() &&
            !platform::show_properties(window_, context_base_path_)) {
            show_status_message(core::tr(L"Properties could not be opened."));
        }
        break;
    case kCommandBackgroundFavorite:
        add_favorite(context_base_path_);
        break;
    case kCommandBackgroundUnfavorite:
        remove_favorite(context_base_path_);
        break;
    case kCommandSidebarOpen:
        navigate_to(sidebar_context_path_, true);
        break;
    case kCommandSidebarOpenTab:
        open_in_new_tab(sidebar_context_path_);
        break;
    case kCommandSidebarNewWindow:
        open_new_window(sidebar_context_path_);
        break;
    case kCommandSidebarSplit:
        open_in_split_view(sidebar_context_path_);
        break;
    case kCommandSidebarPaste:
        paste_clipboard_to(Pane::Primary, sidebar_context_path_);
        break;
    case kCommandSidebarFavorite:
        add_favorite(sidebar_context_path_);
        break;
    case kCommandSidebarUnfavorite:
        remove_favorite(sidebar_context_path_);
        break;
    case kCommandSidebarFavoriteUp:
    case kCommandSidebarFavoriteDown: {
        const int direction = command == kCommandSidebarFavoriteUp ? -1 : 1;
        if (core::move_favorite(settings_.favorites, sidebar_context_path_, direction)) {
            save_settings();
            initialize_sidebar();
            show_status_message(direction < 0 ? core::tr(L"Favorite moved up.")
                                              : core::tr(L"Favorite moved down."));
            invalidate_all();
        }
        break;
    }
    case kCommandSidebarReveal:
        if (!sidebar_context_path_.empty() &&
            !platform::reveal_in_explorer(sidebar_context_path_)) {
            show_status_message(core::tr(L"Explorer could not open this folder."));
        }
        break;
    case kCommandSidebarCopyPath:
        if (platform::set_clipboard_text(window_, sidebar_context_path_)) {
            show_status_message(core::tr(L"Folder path copied."));
        }
        break;
    case kCommandSidebarProperties:
        if (!sidebar_context_path_.empty() &&
            !platform::show_properties(window_, sidebar_context_path_)) {
            show_status_message(core::tr(L"Properties could not be opened."));
        }
        break;
    case kCommandTabClose:
        close_tab(tab_menu_index_);
        break;
    case kCommandTabCloseOthers: {
        if (tab_menu_index_ >= tabs_.size()) {
            break;
        }
        std::size_t keep = tab_menu_index_;
        for (std::size_t i = tabs_.size(); i-- > 0;) {
            if (i == keep) {
                continue;
            }
            close_tab(i);
            if (i < keep) {
                --keep;
            }
        }
        if (keep < tabs_.size()) {
            activate_tab(keep, false);
        }
        break;
    }
    case kCommandTabCloseRight: {
        if (tab_menu_index_ >= tabs_.size()) {
            break;
        }
        const std::size_t index = tab_menu_index_;
        for (std::size_t i = tabs_.size(); i-- > index + 1;) {
            close_tab(i);
        }
        if (index < tabs_.size()) {
            activate_tab(index, false);
        }
        break;
    }
    case kCommandTabReopen:
        reopen_closed_tab();
        break;
    case kCommandTabMoveLeft:
        if (tab_menu_index_ < tabs_.size() && tab_menu_index_ > 0) {
            move_tab(tab_menu_index_, tab_menu_index_ - 1);
        }
        break;
    case kCommandTabMoveRight:
        if (tab_menu_index_ + 1 < tabs_.size()) {
            move_tab(tab_menu_index_, tab_menu_index_ + 1);
        }
        break;
    case kCommandTabDuplicate:
        if (tab_menu_index_ < tabs_.size()) {
            open_in_new_tab(tabs_[tab_menu_index_].path);
        }
        break;
    case kCommandTabNewWindow:
        if (tab_menu_index_ < tabs_.size()) {
            open_new_window(tabs_[tab_menu_index_].path);
        }
        break;
    case kCommandTabSplit:
        if (tab_menu_index_ < tabs_.size()) {
            open_in_split_view(tabs_[tab_menu_index_].path);
        }
        break;
    default:
        break;
    }

    context_entries_.clear();
    context_base_path_.clear();
    invalidate_all();
}

void MainWindow::save_settings() {
    if (settings_path_.empty() || !persist_session_) {
        return;
    }
    if (window_ != nullptr && IsWindow(window_) != FALSE) {
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        if (GetWindowPlacement(window_, &placement) != FALSE) {
            settings_.maximized = placement.showCmd == SW_SHOWMAXIMIZED;
            const RECT& rect = placement.rcNormalPosition;
            const int width = rect.right - rect.left;
            const int height = rect.bottom - rect.top;
            UINT dpi = GetDpiForWindow(window_);
            if (dpi == 0) {
                dpi = 96;
            }
            if (width > 0 && height > 0) {
                settings_.window_width_dip = MulDiv(width, 96, static_cast<int>(dpi));
                settings_.window_height_dip = MulDiv(height, 96, static_cast<int>(dpi));
            }
            settings_.window_x = rect.left;
            settings_.window_y = rect.top;
            settings_.has_window_position = true;
        }
    }
    settings_.sort = sort_;
    settings_.sidebar_width_dip = std::clamp(sidebar_width_dip_, 0, 720);
    settings_.sidebar_visible = sidebar_visible_;
    settings_.split_ratio_percent = std::clamp(
        static_cast<int>(std::lround(split_ratio_ * 100.0f)), 20, 80);
    settings_.split_visible = split_visible_;
    settings_.split_path = split_visible_ ? secondary_path_ : std::wstring{};
    settings_.last_path = current_path_;
    settings_.open_tabs.clear();
    int active_tab = 0;
    for (std::size_t index = 0; index < tabs_.size() && index < 32; ++index) {
        std::wstring path = index == active_tab_ ? current_path_ : tabs_[index].path;
        if (path.empty()) {
            continue;
        }
        if (index == active_tab_) {
            active_tab = static_cast<int>(settings_.open_tabs.size());
        }
        settings_.open_tabs.push_back(std::move(path));
    }
    settings_.active_tab = active_tab;
    core::save_settings(settings_path_, settings_);
}

void MainWindow::show_status_message(std::wstring message) {
    status_message_ = std::move(message);
    if (window_ != nullptr) {
        KillTimer(window_, kStatusTimerId);
        if (!status_message_.empty()) {
            SetTimer(window_, kStatusTimerId, kStatusMessageMs, nullptr);
        }
    }
    invalidate_status();
    notify_accessibility_name(L"status", ui::StatusBar::Describe(build_status_info()));
    if (!status_message_.empty()) {
        notify_accessibility_live_region(L"status");
    }
}

void MainWindow::handle_mouse_move(float x, float y) {
    if (quick_look_.visible()) {
        const int scroll_before = quick_look_.scroll_percent();
        bool changed = title_bar_.OnMouseMove(x, y);
        changed = tab_strip_.OnMouseMove(x, y) || changed;
        changed = toolbar_.OnMouseMove(x, y) || changed;
        changed = quick_look_.OnMouseMove(x, y) || changed;
        if (changed) {
            if (scroll_before != quick_look_.scroll_percent()) {
                invalidate_accessibility();
            }
            invalidate_all();
        }
        return;
    }

    if (toolbar_.showing_path_suggestions()) {
        if (toolbar_.OnSuggestionMouseMove(x, y)) {
            invalidate_all();
        }
        if (ui::contains(toolbar_.suggestions_rect(), x, y)) {
            return;
        }
    }

    bool changed = title_bar_.OnMouseMove(x, y);
    changed = tab_strip_.OnMouseMove(x, y) || changed;
    changed = toolbar_.OnMouseMove(x, y) || changed;
    changed = sidebar_.OnMouseMove(x, y) || changed;
    if (sidebar_visible_) {
        const bool sidebar_hovering = ui::contains(sidebar_divider_rect_, x, y);
        if (sidebar_hovering != sidebar_hovered_) {
            sidebar_hovered_ = sidebar_hovering;
            changed = true;
        }
        if (sidebar_dragging_) {
            resize_sidebar_to(x);
            changed = true;
        }
    }
    const float primary_scroll = file_list_.scroll_offset();
    const float secondary_scroll = secondary_list_.scroll_offset();
    changed = file_list_.OnMouseMove(x, y) || changed;

    if (split_visible_) {
        changed = secondary_list_.OnMouseMove(x, y) || changed;
        const bool hovering = ui::contains(split_divider_rect_, x, y);
        if (hovering != split_hovered_) {
            split_hovered_ = hovering;
            changed = true;
        }
        if (split_dragging_) {
            const float left = sidebar_.bounds().right;
            const float available = std::max(1.0f, renderer_.width() - left);
            split_ratio_ = std::clamp((x - left) / available, 0.2f, 0.8f);
            layout();
            changed = true;
        }
    }

    if (file_list_.scroll_offset() != primary_scroll ||
        secondary_list_.scroll_offset() != secondary_scroll) {
        invalidate_accessibility();
    }
    if (changed) {
        invalidate_all();
    }
    update_tooltip(x, y);
}

std::wstring MainWindow::hover_hint_at(float x, float y) const {
    if (!initialized_ || popup_.visible() || quick_look_.visible() || drag_pending_ ||
        split_dragging_ || sidebar_dragging_) {
        return {};
    }
    const D2D1_POINT_2F point = D2D1::Point2F(x, y);
    if (sidebar_visible_ && ui::contains(sidebar_divider_rect_, point)) {
        return core::tr(L"Drag to resize the sidebar");
    }
    if (ui::contains(tab_strip_.bounds(), point)) {
        if (tab_strip_.CanScrollLeft() &&
            ui::contains(tab_strip_.scroll_left_rect(), point)) {
            return core::tr(L"Scroll tabs left");
        }
        if (tab_strip_.CanScrollRight() &&
            ui::contains(tab_strip_.scroll_right_rect(), point)) {
            return core::tr(L"Scroll tabs right");
        }
        const int index = tab_strip_.TabIndexAt(x, y);
        if (index >= 0 && static_cast<std::size_t>(index) < tabs_.size()) {
            return static_cast<std::size_t>(index) == active_tab_
                       ? current_path_
                       : tabs_[static_cast<std::size_t>(index)].path;
        }
        return {};
    }
    if (ui::contains(toolbar_.bounds(), point)) {
        for (const ui::Toolbar::AccessibilityButton& button : toolbar_.accessibility_buttons()) {
            if (ui::contains(button.rect, point)) {
                return button.name;
            }
        }
        return {};
    }
    if (ui::contains(sidebar_.bounds(), point)) {
        const std::wstring path = sidebar_.PathAt(x, y);
        if (!path.empty()) {
            return path;
        }
        return {};
    }
    const Pane pane = split_visible_ && ui::contains(secondary_list_.bounds(), point)
                          ? Pane::Secondary
                          : Pane::Primary;
    if (ui::contains(list_for(pane).bounds(), point)) {
        if (const std::optional<std::wstring> name = list_for(pane).elided_name_at(x, y)) {
            return *name;
        }
    }
    return {};
}

void MainWindow::update_tooltip(float x, float y) {
    std::wstring hint = hover_hint_at(x, y);
    if (hint == hover_hint_) {
        return;
    }
    hover_hint_ = std::move(hint);
    tooltip_anchor_ = D2D1::Point2F(x, y);
    KillTimer(window_, kTooltipTimerId);
    if (tooltip_visible_) {
        tooltip_visible_ = false;
        tooltip_text_.clear();
        invalidate_accessibility();
        invalidate_all();
    }
    if (!hover_hint_.empty()) {
        SetTimer(window_, kTooltipTimerId, kTooltipDelayMs, nullptr);
    }
}

void MainWindow::hide_tooltip() {
    KillTimer(window_, kTooltipTimerId);
    hover_hint_.clear();
    if (!tooltip_visible_) {
        return;
    }
    tooltip_visible_ = false;
    tooltip_text_.clear();
    invalidate_accessibility();
    invalidate_all();
}

D2D1_RECT_F MainWindow::tooltip_bounds() const {
    if (tooltip_text_.empty() || !initialized_) {
        return D2D1::RectF();
    }
    const float text_width =
        renderer_.measure_text(tooltip_text_, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM);
    const float width = std::min(kTooltipMaxWidth, text_width + 24.0f);
    const float height = 30.0f;
    float left = tooltip_anchor_.x + 14.0f;
    float top = tooltip_anchor_.y + 20.0f;
    const float right_limit = std::max(8.0f, renderer_.width() - 8.0f);
    const float bottom_limit =
        std::max(8.0f, renderer_.height() - ui::kStatusBarHeight - 6.0f);
    if (left + width > right_limit) {
        left = std::max(8.0f, right_limit - width);
    }
    if (top + height > bottom_limit) {
        top = std::max(8.0f, tooltip_anchor_.y - height - 10.0f);
    }
    return D2D1::RectF(left, top, left + width, top + height);
}

void MainWindow::paint_tooltip() {
    if (!tooltip_visible_ || tooltip_text_.empty()) {
        return;
    }
    ID2D1HwndRenderTarget* target = renderer_.target();
    if (target == nullptr) {
        return;
    }
    const D2D1_RECT_F bounds = tooltip_bounds();
    if (bounds.right <= bounds.left) {
        return;
    }
    for (int layer = 3; layer >= 1; --layer) {
        const float spread = static_cast<float>(layer) * 2.1f + 1.5f;
        if (ID2D1SolidColorBrush* shadow = renderer_.brush(
                with_alpha(theme_.shadow, 0.10f + 0.03f * static_cast<float>(3 - layer)))) {
            target->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(bounds.left - spread, bounds.top - spread,
                                bounds.right + spread, bounds.bottom + spread),
                    8.0f + spread * 0.3f, 8.0f + spread * 0.3f),
                shadow);
        }
    }
    if (ID2D1SolidColorBrush* fill = renderer_.brush(theme_.raised)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(bounds, 8.0f, 8.0f), fill);
    }
    if (ID2D1SolidColorBrush* border = renderer_.brush(theme_.border_strong)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(bounds, 8.0f, 8.0f), border, 1.0f);
    }
    const D2D1_RECT_F text_rect =
        D2D1::RectF(bounds.left + 12.0f, bounds.top, bounds.right - 12.0f, bounds.bottom);
    renderer_.push_clip(text_rect);
    renderer_.draw_text(tooltip_text_, text_rect, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                        theme_.text);
    renderer_.pop_clip();
}

void MainWindow::handle_mouse_down(float x, float y, ui::Modifiers modifiers) {
    hide_tooltip();
    if (quick_look_.visible()) {
        const int scroll_before = quick_look_.scroll_percent();
        if (quick_look_.OnMouseDown(x, y)) {
            quick_look_click_ = true;
            if (scroll_before != quick_look_.scroll_percent()) {
                invalidate_accessibility();
            }
            invalidate_all();
            return;
        }
        close_quick_look();
    }

    if (toolbar_.showing_path_suggestions() &&
        ui::contains(toolbar_.suggestions_rect(), D2D1::Point2F(x, y))) {
        toolbar_.OnSuggestionMouseDown(x, y);
        invalidate_all();
        return;
    }

    if (toolbar_.IsEditing() &&
        !ui::contains(toolbar_.editor_rect(), D2D1::Point2F(x, y))) {
        const bool had_suggestions = toolbar_.showing_path_suggestions();
        toolbar_.DismissActiveEditing();
        toolbar_.SetCaretVisible(false);
        if (had_suggestions) {
            notify_accessibility_structure(L"toolbar");
        }
    }
    ui::FileListView& focused_list = list_for(focused_pane());
    if (focused_list.IsRenaming() && !ui::contains(focused_list.bounds(), x, y)) {
        focused_list.CommitRename();
    }

    bool changed = false;
    cancel_drag_candidate();

    if (sidebar_visible_ && ui::contains(sidebar_divider_rect_, x, y)) {
        sidebar_dragging_ = true;
        sidebar_hovered_ = true;
        invalidate_all();
        return;
    }

    if (split_visible_ && ui::contains(split_divider_rect_, x, y)) {
        split_dragging_ = true;
        split_hovered_ = true;
        invalidate_all();
        return;
    }

    if (ui::contains(tab_strip_.bounds(), x, y)) {
        set_focus_area(FocusArea::Tabs);
        changed = tab_strip_.OnMouseDown(x, y);
    } else if (ui::contains(title_bar_.bounds(), x, y)) {
        changed = title_bar_.OnMouseDown(x, y);
    } else if (ui::contains(toolbar_.bounds(), x, y)) {
        changed = toolbar_.OnMouseDown(x, y);
    } else if (ui::contains(sidebar_.bounds(), x, y)) {
        set_focus_area(FocusArea::Sidebar);
        sidebar_.FocusAt(x, y);
        changed = sidebar_.OnMouseDown(x, y);
    } else {
        Pane pane = Pane::Primary;
        if (split_visible_ && ui::contains(secondary_list_.bounds(), x, y)) {
            pane = Pane::Secondary;
        } else if (split_visible_ && ui::contains(secondary_pane_bar_, x, y)) {
            set_focused_pane(Pane::Secondary);
            invalidate_all();
            return;
        } else if (ui::contains(primary_pane_bar_, x, y)) {
            set_focused_pane(Pane::Primary);
            invalidate_all();
            return;
        }

        ui::FileListView& list = list_for(pane);
        if (ui::contains(list.bounds(), x, y)) {
            set_focused_pane(pane);
            set_focus_area(FocusArea::List);
            changed = list.OnMouseDown(x, y, modifiers);
            if (list.CanStartDrag(x, y)) {
                const std::vector<const core::FileEntry*> entries = list.selected_entries();
                drag_paths_.reserve(entries.size());
                for (const core::FileEntry* entry : entries) {
                    if (entry != nullptr) {
                        drag_paths_.push_back(entry_full_path(path_for(pane), *entry));
                    }
                }
                if (!drag_paths_.empty()) {
                    drag_pending_ = true;
                    drag_origin_ = D2D1::Point2F(x, y);
                }
            }
        }
    }
    if (changed) {
        invalidate_all();
    }
}

void MainWindow::handle_mouse_up(float x, float y) {
    if (quick_look_click_) {
        quick_look_click_ = false;
        quick_look_.OnMouseUp(x, y);
        invalidate_all();
        return;
    }
    const bool had_suggestions = toolbar_.showing_path_suggestions();
    if (toolbar_.OnSuggestionMouseUp(x, y)) {
        if (had_suggestions && !toolbar_.showing_path_suggestions()) {
            notify_accessibility_structure(L"toolbar");
        }
        invalidate_all();
        return;
    }
    title_bar_.OnMouseUp(x, y);
    tab_strip_.OnMouseUp(x, y);
    toolbar_.OnMouseUp(x, y);
    sidebar_.OnMouseUp(x, y);
    file_list_.OnMouseUp(x, y);
    if (split_visible_) {
        secondary_list_.OnMouseUp(x, y);
    }
    const bool was_split_dragging = split_dragging_;
    split_dragging_ = false;
    if (was_split_dragging) {
        // The divider position is a layout preference, so keep it even if the
        // session ends without another settings write.
        save_settings();
    }
    const bool was_sidebar_dragging = sidebar_dragging_;
    sidebar_dragging_ = false;
    if (was_sidebar_dragging) {
        save_settings();
    }
    cancel_drag_candidate();
    notify_accessibility_focus();
    invalidate_all();
}

void MainWindow::handle_middle_click(float x, float y) {
    if (tab_strip_.OnMiddleClick(x, y)) {
        invalidate_all();
        return;
    }

    if (ui::contains(sidebar_.bounds(), x, y)) {
        const std::wstring path = sidebar_.PathAt(x, y);
        if (!path.empty()) {
            open_in_new_tab(path);
        }
        return;
    }

    if (split_visible_ && ui::contains(secondary_list_.bounds(), x, y)) {
        const core::FileEntry* entry = secondary_list_.EntryAt(x, y);
        if (entry != nullptr &&
            (entry->is_directory || is_zip_file(entry->name))) {
            open_in_new_tab(core::join_path(secondary_path_, entry->name));
        }
        return;
    }
    if (!ui::contains(file_list_.bounds(), x, y)) {
        return;
    }
    const core::FileEntry* entry = file_list_.EntryAt(x, y);
    if (entry != nullptr &&
        (entry->is_directory || is_zip_file(entry->name))) {
        open_in_new_tab(core::join_path(current_path_, entry->name));
    }
}

void MainWindow::handle_right_click(float x, float y) {
    if (quick_look_.visible()) {
        close_quick_look();
        return;
    }
    if (ui::contains(tab_strip_.bounds(), x, y) && tab_strip_.OnRightClick(x, y)) {
        invalidate_all();
        return;
    }
    if (ui::contains(sidebar_.bounds(), x, y)) {
        sidebar_.OnRightClick(x, y);
        invalidate_all();
        return;
    }
    if (ui::contains(toolbar_.bounds(), x, y)) {
        toolbar_.OnRightClick(x, y);
        invalidate_all();
        return;
    }

    Pane pane = Pane::Primary;
    if (split_visible_ && ui::contains(secondary_list_.bounds(), x, y)) {
        pane = Pane::Secondary;
    } else if (!ui::contains(file_list_.bounds(), x, y)) {
        return;
    }

    set_focused_pane(pane);
    context_anchor_ = D2D1::Point2F(x, y);
    context_pane_ = pane;
    context_base_path_ = path_for(pane);
    if (y < list_for(pane).bounds().top + ui::kListHeaderHeight) {
        show_header_menu(pane, context_anchor_);
        return;
    }
    if (!list_for(pane).OnRightClick(x, y)) {
        if (y >= list_for(pane).bounds().top + ui::kListHeaderHeight) {
            show_background_menu(pane, context_anchor_);
        }
    }
}

void MainWindow::handle_mouse_wheel(float x, float y, float delta) {
    if (quick_look_.visible()) {
        const int zoom_before = quick_look_.zoom_percent();
        const int scroll_before = quick_look_.scroll_percent();
        if (quick_look_.OnMouseWheel(x, y, delta)) {
            if (zoom_before != quick_look_.zoom_percent() ||
                scroll_before != quick_look_.scroll_percent()) {
                invalidate_accessibility();
            }
            invalidate_all();
        }
        return;
    }
    if (ui::contains(tab_strip_.bounds(), x, y) && tab_strip_.OnMouseWheel(delta)) {
        invalidate_accessibility();
        invalidate_all();
        return;
    }
    if (ui::contains(sidebar_.bounds(), x, y) && sidebar_.OnMouseWheel(delta)) {
        invalidate_accessibility();
        invalidate_all();
        return;
    }
    if (split_visible_ && ui::contains(secondary_list_.bounds(), x, y)) {
        if (secondary_list_.OnMouseWheel(x, y, delta, current_modifiers())) {
            invalidate_accessibility();
            invalidate_all();
        }
        return;
    }
    if (file_list_.OnMouseWheel(x, y, delta, current_modifiers())) {
        invalidate_accessibility();
        invalidate_all();
    }
}

void MainWindow::handle_key_down(UINT key, ui::Modifiers modifiers) {
    if (popup_.visible()) {
        popup_.OnKeyDown(key);
        // Keyboard navigation can scroll the row viewport and highlight a new
        // item, so the accessible menu has to be rebuilt.
        invalidate_accessibility();
        invalidate_all();
        return;
    }
    if (list_for(focused_pane()).IsRenaming()) {
        ui::FileListView& list = list_for(focused_pane());
        if (list.OnKeyDown(key, modifiers)) {
            if (list.IsRenaming()) {
                notify_accessibility_value(L"rename.editor", list.rename_text());
            }
            invalidate_all();
        }
        return;
    }
    // Quick Look owns the keyboard while it is open. Keys it does not use
    // dismiss the overlay before the rest of the window sees them, so a
    // shortcut can never act on the list hidden under the card.
    if (quick_look_.visible()) {
        if (key == VK_ESCAPE || key == VK_SPACE) {
            close_quick_look();
            return;
        }
        if (key == VK_RETURN && !modifiers.ctrl && !modifiers.alt) {
            activate_quick_look();
            return;
        }
        if (key == VK_APPS || (key == VK_F10 && modifiers.shift)) {
            close_quick_look();
            return;
        }
        if (!modifiers.ctrl && !modifiers.alt &&
            (key == VK_OEM_PLUS || key == VK_ADD || key == VK_OEM_MINUS ||
             key == VK_SUBTRACT || key == '0' || key == VK_NUMPAD0)) {
            bool zoomed = false;
            if (key == VK_OEM_PLUS || key == VK_ADD) {
                zoomed = quick_look_.ZoomIn();
            } else if (key == VK_OEM_MINUS || key == VK_SUBTRACT) {
                zoomed = quick_look_.ZoomOut();
            } else {
                zoomed = quick_look_.FitImage();
            }
            if (zoomed) {
                invalidate_accessibility();
                invalidate_all();
            }
            return;
        }
        if (!modifiers.ctrl && !modifiers.alt && quick_look_.CanPanImage() &&
            (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN)) {
            // The arrow keys scroll the image like a viewport: the picture moves
            // the opposite way so the pressed direction reveals more content.
            const float step = modifiers.shift ? 80.0f : 24.0f;
            const float dx = key == VK_LEFT    ? step
                             : key == VK_RIGHT ? -step
                                               : 0.0f;
            const float dy = key == VK_UP    ? step
                             : key == VK_DOWN ? -step
                                              : 0.0f;
            if (quick_look_.PanImage(dx, dy)) {
                invalidate_all();
            }
            return;
        }
        if (!modifiers.ctrl && !modifiers.alt && quick_look_.CanScrollText() &&
            (key == VK_PRIOR || key == VK_NEXT || key == VK_HOME || key == VK_END)) {
            const float notches = key == VK_PRIOR   ? -8.0f
                                  : key == VK_NEXT  ? 8.0f
                                  : key == VK_HOME  ? -1.0e6f
                                                    : 1.0e6f;
            if (quick_look_.ScrollText(notches)) {
                invalidate_accessibility();
                invalidate_all();
            }
            return;
        }
        if (!modifiers.ctrl && !modifiers.alt &&
            (key == VK_UP || key == VK_DOWN)) {
            // Moving the selection keeps the preview in step with the list:
            // the next or previous item replaces the card instead of closing
            // it, so a folder can be browsed without pressing Space each time.
            ui::FileListView& list = list_for(focused_pane());
            if (list.has_selection() && list.OnKeyDown(key, modifiers)) {
                invalidate_all();
            }
            return;
        }
        close_quick_look();
    } else if (key == VK_SPACE && !modifiers.ctrl && !modifiers.alt &&
               focus_ == FocusArea::List) {
        open_quick_look();
        return;
    }

    if (key == VK_TAB && !modifiers.ctrl && !modifiers.alt) {
        cycle_focus(modifiers.shift);
        return;
    }
    if (modifiers.ctrl && !modifiers.alt && key == VK_OEM_COMMA) {
        if (toolbar_.IsEditing()) {
            toolbar_.DismissActiveEditing();
        }
        show_settings_menu();
        return;
    }
    if (toolbar_.IsFiltering() && key == VK_RETURN && !modifiers.ctrl && !modifiers.alt) {
        toolbar_.CommitFilterEditing();
        set_focus_area(FocusArea::List);
        if (!list_for(focused_pane()).has_selection()) {
            list_for(focused_pane()).OnKeyDown(VK_DOWN, ui::Modifiers{});
        }
        invalidate_all();
        return;
    }
    if (toolbar_.IsEditing() && modifiers.ctrl && !modifiers.alt) {
        if (key == 'F') {
            if (modifiers.shift) {
                begin_search();
            } else {
                toolbar_.FocusFilter();
                set_focus_area(FocusArea::Path);
            }
            return;
        }
        if (key == 'T') {
            if (modifiers.shift) {
                reopen_closed_tab();
            } else {
                create_new_tab();
            }
            return;
        }
        if (!modifiers.shift && key == 'W') {
            close_tab(active_tab_);
            return;
        }
        if (key == VK_TAB) {
            switch_tab(modifiers.shift ? -1 : 1);
            return;
        }
        if (!modifiers.shift && key >= '1' && key <= '8') {
            const std::size_t index = static_cast<std::size_t>(key - '1');
            if (index < tabs_.size()) {
                activate_tab(index, true);
            }
            return;
        }
    }
    if (toolbar_.IsEditing()) {
        const bool had_suggestions = toolbar_.showing_path_suggestions();
        toolbar_.OnKeyDown(key, modifiers.ctrl, modifiers.shift, modifiers.alt);
        if (toolbar_.showing_path_suggestions()) {
            if (key == VK_DOWN || key == VK_UP) {
                notify_suggestion_selection();
            }
        } else if (had_suggestions) {
            // Escape, Enter and Tab close the drop-down, so its accessible
            // nodes must leave the tree with it.
            notify_accessibility_structure(L"toolbar");
        }
        invalidate_all();
        return;
    }
    if (focus_ == FocusArea::List && !modifiers.ctrl && !modifiers.alt &&
        (key == VK_APPS || (key == VK_F10 && modifiers.shift))) {
        open_context_menu_from_keyboard();
        return;
    }

    if (!modifiers.ctrl && !modifiers.alt &&
        (key == VK_APPS || (key == VK_F10 && modifiers.shift))) {
        if (focus_ == FocusArea::Sidebar) {
            const int item = sidebar_.focused_item();
            if (item >= 0 && static_cast<std::size_t>(item) < sidebar_.items().size()) {
                const D2D1_RECT_F row = sidebar_.item_rect(static_cast<std::size_t>(item));
                const std::wstring& path =
                    sidebar_.items()[static_cast<std::size_t>(item)].path;
                if (path == kNetworkRootPath) {
                    show_network_menu(D2D1::Point2F(row.left + 16.0f, row.bottom - 6.0f));
                } else {
                    show_sidebar_menu(path,
                                      D2D1::Point2F(row.left + 16.0f, row.bottom - 6.0f));
                }
            }
            return;
        }
        if (focus_ == FocusArea::Tabs && !tabs_.empty()) {
            const D2D1_RECT_F tab = tab_strip_.tab_rect(active_tab_);
            show_tab_menu(active_tab_, D2D1::Point2F(tab.left + 24.0f, tab.bottom - 6.0f));
            return;
        }
    }

    if (focus_ == FocusArea::Tabs && !modifiers.ctrl && !modifiers.alt) {
        switch (key) {
        case VK_LEFT:
            switch_tab(-1);
            notify_accessibility_focus();
            invalidate_all();
            return;
        case VK_RIGHT:
            switch_tab(1);
            notify_accessibility_focus();
            invalidate_all();
            return;
        case VK_HOME:
            if (!tabs_.empty()) {
                activate_tab(0, true);
                notify_accessibility_focus();
            }
            return;
        case VK_END:
            if (!tabs_.empty()) {
                activate_tab(tabs_.size() - 1, true);
                notify_accessibility_focus();
            }
            return;
        case VK_ESCAPE:
            set_focus_area(FocusArea::List);
            return;
        default:
            break;
        }
    }

    if (focus_ == FocusArea::Sidebar && !modifiers.ctrl && !modifiers.alt) {
        switch (key) {
        case VK_UP:
            if (sidebar_.MoveFocus(-1)) {
                notify_accessibility_focus();
                invalidate_all();
            }
            return;
        case VK_DOWN:
            if (sidebar_.MoveFocus(1)) {
                notify_accessibility_focus();
                invalidate_all();
            }
            return;
        case VK_HOME:
            sidebar_.FocusFirst();
            notify_accessibility_focus();
            invalidate_all();
            return;
        case VK_END:
            sidebar_.FocusLast();
            notify_accessibility_focus();
            invalidate_all();
            return;
        case VK_RETURN:
            if (sidebar_.ActivateFocused()) {
                notify_accessibility_focus();
                invalidate_all();
            }
            return;
        case VK_ESCAPE:
            set_focus_area(FocusArea::List);
            return;
        default:
            break;
        }
    }

    if (key == VK_F5 || (modifiers.ctrl && key == 'R')) {
        refresh();
        return;
    }
    if (modifiers.ctrl && !modifiers.alt && key == 'Z') {
        if (modifiers.shift) {
            redo_rename();
        } else {
            undo_rename();
        }
        return;
    }
    if (modifiers.ctrl && !modifiers.alt && key == 'Y') {
        redo_rename();
        return;
    }
    if (key == VK_F6 && split_visible_) {
        close_quick_look();
        set_focused_pane(active_pane_ == Pane::Primary ? Pane::Secondary : Pane::Primary);
        if (focus_ == FocusArea::List) {
            ensure_list_keyboard_selection();
            notify_accessibility_focus();
            invalidate_all();
        }
        return;
    }
    if (modifiers.ctrl && modifiers.shift && key == 'E') {
        toggle_split();
        return;
    }
    if (modifiers.ctrl && !modifiers.alt && !modifiers.shift && key == 'B') {
        toggle_sidebar();
        return;
    }
    if (modifiers.ctrl && modifiers.shift && key == 'T') {
        reopen_closed_tab();
        return;
    }
    if (modifiers.ctrl && key == 'T') {
        create_new_tab();
        return;
    }
    if (modifiers.ctrl && key == 'W') {
        close_tab(active_tab_);
        return;
    }
    if (modifiers.ctrl && modifiers.shift &&
        (key == VK_PRIOR || key == VK_NEXT)) {
        const int target =
            static_cast<int>(active_tab_) + (key == VK_PRIOR ? -1 : 1);
        if (!tabs_.empty() && target >= 0 &&
            target < static_cast<int>(tabs_.size())) {
            move_tab(active_tab_, static_cast<std::size_t>(target));
        }
        return;
    }
    if (modifiers.ctrl && key == VK_TAB) {
        switch_tab(modifiers.shift ? -1 : 1);
        return;
    }
    if (modifiers.ctrl && key >= '1' && key <= '8') {
        const std::size_t index = static_cast<std::size_t>(key - '1');
        if (index < tabs_.size()) {
            activate_tab(index, true);
        }
        return;
    }
    if (modifiers.ctrl && key == '9' && !tabs_.empty()) {
        activate_tab(tabs_.size() - 1, true);
        return;
    }
    if (modifiers.ctrl && key == 'L') {
        toolbar_.FocusPathForEditing();
        set_focus_area(FocusArea::Path);
        return;
    }
    if (modifiers.ctrl && modifiers.shift && key == 'F') {
        begin_search();
        return;
    }
    if (modifiers.ctrl && key == 'F') {
        toolbar_.FocusFilter();
        set_focus_area(FocusArea::Path);
        return;
    }
    if (key == VK_ESCAPE && !tabs_.empty() && tabs_[active_tab_].search_active &&
        focused_pane() == Pane::Primary) {
        end_search(true);
        return;
    }
    if (key == VK_ESCAPE && !list_for(focused_pane()).filter().empty()) {
        toolbar_.ClearFilter();
        return;
    }
    if (modifiers.ctrl && modifiers.shift && key == 'H') {
        handle_command(kCommandToggleHidden);
        return;
    }
    if (modifiers.ctrl && modifiers.shift && key == 'S') {
        handle_command(kCommandToggleSystem);
        return;
    }
    if (focus_ == FocusArea::List && modifiers.ctrl && modifiers.shift && key == 'C') {
        copy_selected_paths(focused_pane());
        return;
    }
    if (focus_ == FocusArea::List && modifiers.ctrl && !modifiers.shift && key == 'C') {
        copy_selection(focused_pane(), false);
        return;
    }
    if (focus_ == FocusArea::List && modifiers.ctrl && !modifiers.shift && key == 'X') {
        copy_selection(focused_pane(), true);
        return;
    }
    if (focus_ == FocusArea::List && modifiers.ctrl && !modifiers.shift && key == 'V') {
        paste_clipboard(focused_pane());
        return;
    }
    if (focus_ == FocusArea::List && modifiers.ctrl && modifiers.shift && key == 'N') {
        create_folder(focused_pane());
        return;
    }
    if (modifiers.ctrl && !modifiers.shift && key == 'N') {
        open_new_window(path_for(focused_pane()));
        return;
    }
    if (focus_ == FocusArea::List && key == VK_F2) {
        begin_rename();
        return;
    }
    if (focus_ == FocusArea::List && key == VK_DELETE) {
        delete_selection(focused_pane(), modifiers.shift);
        return;
    }
    if (focus_ == FocusArea::List && key == VK_BACK) {
        if (list_for(focused_pane()).IsTypeAheadActive() &&
            list_for(focused_pane()).OnKeyDown(key, modifiers)) {
            invalidate_all();
            return;
        }
        go_up();
        return;
    }
    if (focus_ == FocusArea::List && list_for(focused_pane()).OnKeyDown(key, modifiers)) {
        invalidate_all();
    }
}

void MainWindow::handle_sys_key_down(UINT key, ui::Modifiers modifiers) {
    if (!modifiers.alt) {
        return;
    }
    // Quick Look owns the keyboard while it is open. Alt combinations are
    // commands like Back, Edit path and Properties, so the preview has to leave
    // before they run; otherwise an editor or property sheet appears under a
    // stale card.
    if (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == 'D' ||
        key == VK_RETURN) {
        close_quick_look();
    }
    // Back, forward, parent and Properties run against the folder on screen.
    // An open address editor still shows the folder that was left behind, so it
    // is cancelled first instead of leaving stale text focused over the new
    // listing. Alt+D keeps the editor and selects the current path again.
    if (key != 'D' && toolbar_.IsEditing() &&
        (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_RETURN)) {
        toolbar_.DismissActiveEditing();
        toolbar_.SetCaretVisible(false);
    }
    // The inline rename editor is a text field like the address editor, but a
    // navigation command must not silently throw away the typed name when it
    // changes the folder. Commit it first, exactly like clicking outside the
    // list, and keep the rename's pending selection from landing in the folder
    // the command navigates to.
    if (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == 'D' ||
        key == VK_RETURN) {
        if (ui::FileListView& list = list_for(focused_pane()); list.IsRenaming()) {
            list.CommitRename();
            if (key == VK_LEFT || key == VK_RIGHT || key == VK_UP) {
                if (focused_pane() == Pane::Secondary) {
                    secondary_pending_select_name_.clear();
                } else {
                    pending_select_name_.clear();
                }
            }
        }
    }
    switch (key) {
    case VK_LEFT:
        go_back();
        return;
    case VK_RIGHT:
        go_forward();
        return;
    case VK_UP:
        go_up();
        return;
    case 'D':
        toolbar_.FocusPathForEditing();
        set_focus_area(FocusArea::Path);
        return;
    case VK_RETURN:
        context_entries_ = list_for(focused_pane()).selected_entries();
        context_pane_ = focused_pane();
        context_base_path_ = path_for(focused_pane());
        if (!context_entries_.empty()) {
            handle_command(kCommandContextProperties);
        } else if (!platform::locate_archive(context_base_path_).valid()) {
            // Explorer also shows the folder's own Properties from Alt+Enter
            // when nothing is selected.
            handle_command(kCommandBackgroundProperties);
        }
        return;
    default:
        break;
    }
    DefWindowProcW(window_, WM_SYSKEYDOWN, key, 0);
}

void MainWindow::handle_editing_changed(bool editing) {
    focus_ = editing ? FocusArea::Path : FocusArea::List;
    tab_strip_.SetKeyboardFocus(false);
    sidebar_.SetKeyboardFocus(false);
    caret_visible_ = true;
    toolbar_.SetCaretVisible(true);
    if (!editing) {
        // A late completion result must never reopen a closed editor.
        completion_text_.clear();
        completion_token_ = 0;
    }
    // Entering or leaving an editor changes which toolbar children exist (the
    // filter box and the collapsed-path button), so refresh and republish.
    update_toolbar();
    notify_accessibility_structure(L"toolbar");
    notify_accessibility_focus();
    invalidate_all();
}

void MainWindow::set_focus_area(FocusArea area) {
    if (area != FocusArea::Path && toolbar_.IsEditing()) {
        toolbar_.CommitActiveEditing();
    }
    focus_ = area;
    tab_strip_.SetKeyboardFocus(area == FocusArea::Tabs);
    sidebar_.SetKeyboardFocus(area == FocusArea::Sidebar);
    if (area == FocusArea::Sidebar) {
        sidebar_.FocusCurrent();
    }
    if (area == FocusArea::Path) {
        if (!toolbar_.IsEditing()) {
            toolbar_.FocusPathForEditing();
        }
        caret_visible_ = true;
        toolbar_.SetCaretVisible(true);
    } else {
        toolbar_.SetCaretVisible(false);
    }
    notify_accessibility_focus();
    invalidate_all();
}

void MainWindow::cycle_focus(bool backwards) {
    if (quick_look_.visible()) {
        close_quick_look();
    }
    FocusArea next = FocusArea::List;
    switch (focus_) {
    case FocusArea::Tabs:
        next = backwards ? FocusArea::List : FocusArea::Path;
        break;
    case FocusArea::Path:
        next = backwards ? FocusArea::Tabs
                         : (sidebar_visible_ ? FocusArea::Sidebar : FocusArea::List);
        break;
    case FocusArea::Sidebar:
        next = backwards ? FocusArea::Path : FocusArea::List;
        break;
    case FocusArea::List:
    default:
        next = backwards ? (sidebar_visible_ ? FocusArea::Sidebar : FocusArea::Path)
                         : FocusArea::Tabs;
        break;
    }
    if (next == FocusArea::List) {
        ensure_list_keyboard_selection();
    }
    set_focus_area(next);
}

void MainWindow::ensure_list_keyboard_selection() {
    ui::FileListView& list = list_for(focused_pane());
    if (list.has_selection() || list.row_count() == 0) {
        return;
    }
    std::size_t row = list.focused_row().value_or(0);
    if (row >= list.row_count()) {
        row = 0;
    }
    list.select_row(row, false, false);
}

std::wstring MainWindow::focus_accessibility_id() const {
    switch (focus_) {
    case FocusArea::Tabs:
        if (active_tab_ < tabs_.size()) {
            return L"tab." + std::to_wstring(active_tab_);
        }
        return L"tabs";
    case FocusArea::Path:
        return toolbar_.IsFiltering() ? L"toolbar.filter" : L"toolbar.path";
    case FocusArea::Sidebar: {
        const int item = sidebar_.focused_item();
        if (item >= 0 && static_cast<std::size_t>(item) < sidebar_.items().size()) {
            return L"sidebar." + std::to_wstring(item);
        }
        return L"sidebar";
    }
    case FocusArea::List:
    default: {
        const Pane pane = focused_pane();
        const ui::FileListView& list = list_for(pane);
        if (list.IsRenaming()) {
            return L"rename.editor";
        }
        if (const std::optional<std::size_t> row = list.focused_row()) {
            if (const core::FileEntry* entry = list.row_entry(*row)) {
                return accessibility_entry_id(pane, *row, entry->name);
            }
        }
        return pane == Pane::Primary ? L"pane.primary.list" : L"pane.secondary.list";
    }
    }
}

void MainWindow::notify_accessibility_focus() {
    if (accessibility_ != nullptr) {
        accessibility_->NotifyFocusChanged(focus_accessibility_id());
    }
}

void MainWindow::invalidate_all() {
    if (window_ != nullptr) {
        InvalidateRect(window_, nullptr, FALSE);
    }
}

void MainWindow::invalidate_status() {
    if (window_ == nullptr) {
        return;
    }
    RECT client{};
    GetClientRect(window_, &client);
    UINT dpi = GetDpiForWindow(window_);
    if (dpi == 0) {
        dpi = 96;
    }
    const int height = MulDiv(static_cast<int>(ui::kStatusBarHeight), static_cast<int>(dpi), 96);
    RECT status_rect = client;
    status_rect.top = std::max(status_rect.top, status_rect.bottom - height - 1);
    InvalidateRect(window_, &status_rect, FALSE);
}

D2D1_POINT_2F MainWindow::client_to_dip(LPARAM lparam) const {
    const float scale = dip_scale();
    return D2D1::Point2F(static_cast<float>(GET_X_LPARAM(lparam)) / scale,
                         static_cast<float>(GET_Y_LPARAM(lparam)) / scale);
}

D2D1_POINT_2F MainWindow::screen_to_dip(LPARAM lparam) const {
    POINT point{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    ScreenToClient(window_, &point);
    const float scale = dip_scale();
    return D2D1::Point2F(static_cast<float>(point.x) / scale,
                         static_cast<float>(point.y) / scale);
}

float MainWindow::dip_scale() const {
    if (initialized_) {
        return std::max(1.0f, renderer_.dpi() / 96.0f);
    }
    UINT dpi = window_ != nullptr ? GetDpiForWindow(window_) : 96;
    if (dpi == 0) {
        dpi = 96;
    }
    return static_cast<float>(dpi) / 96.0f;
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_NCCALCSIZE:
        if (wparam != FALSE) {
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);
            if (params == nullptr) {
                return 0;
            }
            if (IsZoomed(window_) != FALSE) {
                MONITORINFO monitor{};
                monitor.cbSize = sizeof(monitor);
                if (GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST),
                                    &monitor) != FALSE) {
                    params->rgrc[0] = monitor.rcWork;
                }
            }
            return 0;
        }
        return DefWindowProcW(window_, message, wparam, lparam);

    case WM_NCHITTEST: {
        POINT screen{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        RECT window_rect{};
        GetWindowRect(window_, &window_rect);
        const UINT dpi = GetDpiForWindow(window_);
        const int frame = std::max(
            4, GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
                   GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi));
        const int width = window_rect.right - window_rect.left;
        const int height = window_rect.bottom - window_rect.top;
        const int x = screen.x - window_rect.left;
        const int y = screen.y - window_rect.top;
        const bool left = x < frame;
        const bool right = x >= width - frame;
        const bool top = y < frame;
        const bool bottom = y >= height - frame;

        if (IsZoomed(window_) == FALSE) {
            if (top && left) {
                return HTTOPLEFT;
            }
            if (top && right) {
                return HTTOPRIGHT;
            }
            if (bottom && left) {
                return HTBOTTOMLEFT;
            }
            if (bottom && right) {
                return HTBOTTOMRIGHT;
            }
            if (left) {
                return HTLEFT;
            }
            if (right) {
                return HTRIGHT;
            }
            if (top) {
                return HTTOP;
            }
            if (bottom) {
                return HTBOTTOM;
            }
        }

        POINT client = screen;
        ScreenToClient(window_, &client);
        const float scale = dip_scale();
        const D2D1_POINT_2F point =
            D2D1::Point2F(static_cast<float>(client.x) / scale,
                          static_cast<float>(client.y) / scale);
        if (ui::contains(title_bar_.maximize_rect(), point.x, point.y)) {
            // Exposing the custom button as the real maximize hit target lets
            // Windows 11 show its snap layout flyout while hovering here.
            return HTMAXBUTTON;
        }
        if (!ui::contains(tab_strip_.bounds(), point) &&
            title_bar_.IsCaptionPoint(point.x, point.y)) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_NCLBUTTONDOWN:
        if (wparam == HTMAXBUTTON) {
            ShowWindow(window_, IsZoomed(window_) != FALSE ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        }
        return DefWindowProcW(window_, message, wparam, lparam);

    case WM_NCRBUTTONUP:
        if (wparam == HTCAPTION) {
            show_system_menu(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
            return 0;
        }
        return DefWindowProcW(window_, message, wparam, lparam);

    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        UINT dpi = GetDpiForWindow(window_);
        if (dpi == 0) {
            dpi = 96;
        }
        info->ptMinTrackSize.x = MulDiv(960, static_cast<int>(dpi), 96);
        info->ptMinTrackSize.y = MulDiv(620, static_cast<int>(dpi), 96);

        // A popup frame would otherwise maximize over the taskbar. Pin the
        // maximized bounds to the monitor's work area.
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST),
                            &monitor) != FALSE) {
            info->ptMaxPosition.x = monitor.rcWork.left - monitor.rcMonitor.left;
            info->ptMaxPosition.y = monitor.rcWork.top - monitor.rcMonitor.top;
            info->ptMaxSize.x = monitor.rcWork.right - monitor.rcWork.left;
            info->ptMaxSize.y = monitor.rcWork.bottom - monitor.rcWork.top;
        }
        return 0;
    }

    case WM_MOVE:
        hide_tooltip();
        invalidate_accessibility();
        return 0;

    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED) {
            UINT dpi = GetDpiForWindow(window_);
            if (dpi == 0) {
                dpi = 96;
            }
            renderer_.Resize(LOWORD(lparam), HIWORD(lparam), static_cast<float>(dpi));
            if (initialized_) {
                hide_tooltip();
                layout();
                invalidate_all();
            }
        }
        return 0;

    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        if (suggested != nullptr) {
            SetWindowPos(window_, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT paint_struct{};
        BeginPaint(window_, &paint_struct);
        if (initialized_) {
            paint();
        }
        EndPaint(window_, &paint_struct);
        return 0;
    }

    case WM_ACTIVATE:
        active_ = LOWORD(wparam) != WA_INACTIVE;
        if (!active_) {
            hide_tooltip();
            title_bar_.OnMouseLeave();
            tab_strip_.OnMouseLeave();
            toolbar_.OnMouseLeave();
            sidebar_.OnMouseLeave();
            file_list_.OnMouseLeave();
            if (split_visible_) {
                secondary_list_.OnMouseLeave();
            }
            if (popup_.visible()) {
                popup_.Dismiss();
            }
        }
        invalidate_all();
        return 0;

    case WM_SETTINGCHANGE: {
        const bool high_contrast_changed =
            platform::system_uses_high_contrast() != theme_.high_contrast;
        if (high_contrast_changed ||
            (settings_.theme == core::ThemeMode::System &&
             (lparam == 0 ||
              wcscmp(reinterpret_cast<LPCWSTR>(lparam), L"ImmersiveColorSet") == 0))) {
            apply_theme();
        }
        return 0;
    }

    case WM_THEMECHANGED:
        apply_theme();
        return 0;

    case WM_DEVICECHANGE:
        if (wparam == DBT_DEVNODES_CHANGED || wparam == DBT_DEVICEARRIVAL ||
            wparam == DBT_DEVICEREMOVECOMPLETE) {
            SetTimer(window_, kDrivesRefreshTimerId, kWatchDebounceMs, nullptr);
        }
        return TRUE;

    case WM_TIMER:
        if (wparam == kCaretTimerId) {
            if (toolbar_.IsEditing() && active_) {
                caret_visible_ = !caret_visible_;
                toolbar_.SetCaretVisible(caret_visible_);
                invalidate_all();
            } else if (list_for(focused_pane()).IsRenaming() && active_) {
                caret_visible_ = !caret_visible_;
                list_for(focused_pane()).SetCaretVisible(caret_visible_);
                invalidate_all();
            }
        } else if (wparam == kMetricsTimerId) {
            metrics_.Sample();
            invalidate_status();
        } else if (wparam == kStatusTimerId) {
            KillTimer(window_, kStatusTimerId);
            status_message_.clear();
            invalidate_status();
            notify_accessibility_name(L"status", ui::StatusBar::Describe(build_status_info()));
        } else if (wparam == kDropRefreshTimerId) {
            KillTimer(window_, kDropRefreshTimerId);
            refresh_pane(Pane::Primary);
            if (split_visible_) {
                refresh_pane(Pane::Secondary);
            }
        } else if (wparam == kDrivesRefreshTimerId) {
            KillTimer(window_, kDrivesRefreshTimerId);
            drives_ = platform::enumerate_drives();
            initialize_sidebar();
            invalidate_all();
        } else if (wparam == kSpringOpenTimerId) {
            KillTimer(window_, kSpringOpenTimerId);
            const std::wstring path = std::move(spring_open_path_);
            spring_open_path_.clear();
            if (!path.empty() && path == drop_destination_) {
                if (spring_open_pane_ == Pane::Secondary && split_visible_) {
                    navigate_secondary_to(path, true);
                } else {
                    navigate_primary_to(path, true);
                }
                invalidate_all();
            }
        } else if (wparam == kSearchTimerId) {
            KillTimer(window_, kSearchTimerId);
            if (!tabs_.empty() && tabs_[active_tab_].search_active) {
                start_search(tabs_[active_tab_].search_query);
            }
        } else if (wparam == kWatchTimerId) {
            KillTimer(window_, kWatchTimerId);
            if (initialized_ && !current_path_.empty()) {
                if (loading_ || file_list_.IsRenaming()) {
                    SetTimer(window_, kWatchTimerId, kWatchDebounceMs, nullptr);
                } else {
                    refresh_pane(Pane::Primary);
                }
            }
        } else if (wparam == kTooltipTimerId) {
            KillTimer(window_, kTooltipTimerId);
            if (!hover_hint_.empty() && !popup_.visible() && !quick_look_.visible() &&
                !drag_pending_ && !split_dragging_) {
                tooltip_text_ = hover_hint_;
                tooltip_visible_ = true;
                invalidate_accessibility();
                invalidate_all();
            }
        } else if (wparam == kSecondaryWatchTimerId) {
            KillTimer(window_, kSecondaryWatchTimerId);
            if (initialized_ && split_visible_ && !secondary_path_.empty()) {
                if (secondary_loading_ || secondary_list_.IsRenaming()) {
                    SetTimer(window_, kSecondaryWatchTimerId, kWatchDebounceMs, nullptr);
                } else {
                    refresh_pane(Pane::Secondary);
                }
            }
        }
        return 0;

    case WM_MOUSEMOVE: {
        if (!initialized_) {
            return 0;
        }
        if (!tracking_mouse_) {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window_;
            TrackMouseEvent(&track);
            tracking_mouse_ = true;
        }
        const D2D1_POINT_2F point = client_to_dip(lparam);
        if (popup_.visible()) {
            if (popup_.OnMouseMove(point.x, point.y)) {
                invalidate_all();
            }
            return 0;
        }
        if (drag_pending_) {
            if ((GetKeyState(VK_LBUTTON) & 0x8000) == 0) {
                cancel_drag_candidate();
            } else {
                const float scale = dip_scale();
                const float dx = (point.x - drag_origin_.x) * scale;
                const float dy = (point.y - drag_origin_.y) * scale;
                if (std::abs(dx) >= GetSystemMetrics(SM_CXDRAG) ||
                    std::abs(dy) >= GetSystemMetrics(SM_CYDRAG)) {
                    start_drag_from_list();
                    return 0;
                }
            }
        }
        handle_mouse_move(point.x, point.y);
        return 0;
    }

    case WM_NCMOUSEMOVE: {
        if (!nc_tracking_mouse_) {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE | TME_NONCLIENT;
            track.hwndTrack = window_;
            TrackMouseEvent(&track);
            nc_tracking_mouse_ = true;
        }
        const D2D1_POINT_2F point = screen_to_dip(lparam);
        if (title_bar_.OnMouseMove(point.x, point.y)) {
            invalidate_all();
        }
        return 0;
    }

    case WM_NCMOUSELEAVE:
        nc_tracking_mouse_ = false;
        title_bar_.OnMouseLeave();
        invalidate_all();
        return 0;

    case WM_MOUSELEAVE:
        tracking_mouse_ = false;
        hide_tooltip();
        title_bar_.OnMouseLeave();
        tab_strip_.OnMouseLeave();
        toolbar_.OnMouseLeave();
        sidebar_.OnMouseLeave();
        file_list_.OnMouseLeave();
        if (split_visible_) {
            secondary_list_.OnMouseLeave();
        }
        split_hovered_ = false;
        if (popup_.visible()) {
            popup_.OnMouseMove(-1.0f, -1.0f);
        }
        invalidate_all();
        return 0;

    case WM_LBUTTONDOWN: {
        if (!initialized_) {
            return 0;
        }
        SetFocus(window_);
        SetCapture(window_);
        const D2D1_POINT_2F point = client_to_dip(lparam);
        if (popup_.visible()) {
            popup_.OnMouseDown(point.x, point.y);
            invalidate_all();
            return 0;
        }
        handle_mouse_down(point.x, point.y, current_modifiers());
        return 0;
    }

    case WM_LBUTTONUP: {
        const D2D1_POINT_2F point = client_to_dip(lparam);
        if (popup_.visible()) {
            popup_.OnMouseUp(point.x, point.y);
        } else {
            handle_mouse_up(point.x, point.y);
        }
        if (GetCapture() == window_) {
            ReleaseCapture();
        }
        invalidate_all();
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        if (popup_.visible() || !initialized_) {
            return 0;
        }
        const D2D1_POINT_2F point = client_to_dip(lparam);
        if (quick_look_.visible()) {
            if (quick_look_.OnDoubleClick(point.x, point.y)) {
                invalidate_accessibility();
                invalidate_all();
            }
            return 0;
        }
        if (ui::contains(tab_strip_.bounds(), point)) {
            set_focus_area(FocusArea::Tabs);
            tab_strip_.OnDoubleClick(point.x, point.y);
            invalidate_all();
        } else if (split_visible_ &&
                   ui::contains(secondary_list_.bounds(), point)) {
            set_focused_pane(Pane::Secondary);
            set_focus_area(FocusArea::List);
            secondary_list_.OnMouseDoubleClick(point.x, point.y);
            invalidate_all();
        } else if (ui::contains(file_list_.bounds(), point)) {
            set_focused_pane(Pane::Primary);
            set_focus_area(FocusArea::List);
            file_list_.OnMouseDoubleClick(point.x, point.y);
            invalidate_all();
        }
        return 0;
    }

    case WM_MBUTTONDOWN: {
        if (!initialized_ || popup_.visible()) {
            return 0;
        }
        SetFocus(window_);
        const D2D1_POINT_2F point = client_to_dip(lparam);
        handle_middle_click(point.x, point.y);
        return 0;
    }

    case WM_XBUTTONDOWN: {
        if (!initialized_) {
            return 0;
        }
        if (popup_.visible()) {
            popup_.Dismiss();
            invalidate_all();
            return TRUE;
        }
        const WORD button = GET_XBUTTON_WPARAM(wparam);
        if (button == XBUTTON1) {
            go_back();
        } else if (button == XBUTTON2) {
            go_forward();
        }
        return TRUE;
    }

    case WM_RBUTTONUP: {
        if (!initialized_) {
            return 0;
        }
        if (popup_.visible()) {
            popup_.Dismiss();
            invalidate_all();
            return 0;
        }
        SetFocus(window_);
        const D2D1_POINT_2F point = client_to_dip(lparam);
        handle_right_click(point.x, point.y);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        if (!initialized_) {
            return 0;
        }
        hide_tooltip();
        const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam));
        if (popup_.visible()) {
            if (popup_.OnMouseWheel(delta)) {
                invalidate_accessibility();
                invalidate_all();
            }
            return 0;
        }
        const D2D1_POINT_2F point = screen_to_dip(lparam);
        if (toolbar_.showing_path_suggestions() &&
            ui::contains(toolbar_.suggestions_rect(), point.x, point.y)) {
            // The suggestion card is capped at eight rows, so a wheel over it
            // must not scroll the list that it covers.
            return 0;
        }
        handle_mouse_wheel(point.x, point.y, delta);
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            POINT cursor{};
            GetCursorPos(&cursor);
            ScreenToClient(window_, &cursor);
            const float scale = dip_scale();
            const float x = static_cast<float>(cursor.x) / scale;
            const float y = static_cast<float>(cursor.y) / scale;
            if (!popup_.visible() && sidebar_visible_ &&
                (sidebar_dragging_ || ui::contains(sidebar_divider_rect_, x, y))) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            if (!popup_.visible() && split_visible_ &&
                (split_dragging_ || ui::contains(split_divider_rect_, x, y))) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            if (!popup_.visible() && toolbar_.WantsTextCursor(x, y)) {
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                return TRUE;
            }
            if (!popup_.visible() && file_list_.WantsResizeCursor(x, y)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            if (!popup_.visible() && split_visible_ &&
                secondary_list_.WantsResizeCursor(x, y)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        return DefWindowProcW(window_, message, wparam, lparam);

    case WM_KEYDOWN:
        if (!initialized_) {
            return 0;
        }
        hide_tooltip();
        handle_key_down(static_cast<UINT>(wparam), current_modifiers());
        return 0;

    case WM_SYSKEYDOWN: {
        const ui::Modifiers modifiers = current_modifiers();
        if (modifiers.alt) {
            handle_sys_key_down(static_cast<UINT>(wparam), modifiers);
            return 0;
        }
        return DefWindowProcW(window_, message, wparam, lparam);
    }

    case WM_CHAR:
        if (initialized_ && toolbar_.IsEditing()) {
            toolbar_.OnChar(static_cast<wchar_t>(wparam));
            invalidate_all();
        } else if (initialized_ && focus_ == FocusArea::List && !popup_.visible()) {
            ui::FileListView& list = list_for(focused_pane());
            if (list.OnChar(static_cast<wchar_t>(wparam))) {
                if (list.IsRenaming()) {
                    notify_accessibility_value(L"rename.editor", list.rename_text());
                }
                invalidate_all();
            }
        }
        return 0;

    case WM_SYSCHAR:
        return 0;

    case WM_GETOBJECT:
        if (static_cast<LONG>(lparam) == UiaRootObjectId) {
            initialize_accessibility();
            if (accessibility_ != nullptr) {
                return UiaReturnRawElementProvider(window_, wparam, lparam,
                                                   accessibility_->Root());
            }
        }
        return DefWindowProcW(window_, message, wparam, lparam);

    case WM_SETFOCUS:
        if (toolbar_.IsEditing()) {
            caret_visible_ = true;
            toolbar_.SetCaretVisible(true);
            invalidate_all();
        }
        notify_accessibility_focus();
        return 0;

    case kAccessibilityMessage: {
        if (lparam == 0) {
            if (accessibility_ != nullptr) {
                accessibility_->Invalidate();
            }
            return 0;
        }
        std::unique_ptr<AccessibilityActionRequest> request(
            reinterpret_cast<AccessibilityActionRequest*>(lparam));
        if (request != nullptr) {
            accessibility_action(request->id, request->action, request->value);
        }
        return 0;
    }

    case WM_KILLFOCUS:
        toolbar_.SetCaretVisible(false);
        invalidate_all();
        return 0;

    case kDirectoryMessage:
        on_directory_result();
        on_secondary_result();
        return 0;

    case kThumbnailMessage: {
        if (!initialized_ || !thumbnail_loader_) {
            return 0;
        }
        core::ThumbnailImage image;
        bool changed = false;
        while (thumbnail_loader_->TryTake(image)) {
            file_list_.SetThumbnail(image);
            secondary_list_.SetThumbnail(image);
            changed = true;
        }
        if (changed) {
            invalidate_all();
        }
        return 0;
    }

    case kCompletionMessage:
        on_completion_result();
        return 0;

    case kNetworkMessage: {
        if (drain_network_results()) {
            invalidate_all();
        }
        return 0;
    }

    case kPreviewReadyMessage: {
        if (!initialized_ || !preview_loader_ || !quick_look_.visible()) {
            return 0;
        }
        const std::uint64_t generation = static_cast<std::uint64_t>(wparam);
        if (generation != preview_generation_) {
            return 0;
        }
        services::PreviewResult result;
        if (preview_loader_->TryTake(generation, result)) {
            quick_look_.SetPreview(std::move(result));
            notify_accessibility_structure(L"root");
            invalidate_all();
        }
        return 0;
    }

    case kDirectoryChangedMessage:
        SetTimer(window_, kWatchTimerId, kWatchDebounceMs, nullptr);
        return 0;

    case kSecondaryDirectoryChangedMessage:
        SetTimer(window_, kSecondaryWatchTimerId, kWatchDebounceMs, nullptr);
        return 0;

    case platform::kFileOperationFinishedMessage:
        on_file_operation_finished(wparam, lparam);
        return 0;

    case platform::kArchiveEditOpenedMessage:
        on_archive_edit_opened(wparam, lparam);
        return 0;

    case platform::kArchiveEditSavedMessage:
        on_archive_edit_saved(wparam, lparam);
        return 0;

    case WM_COPYDATA: {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
        std::wstring old_path;
        std::wstring new_path;
        if (data == nullptr || !parse_path_rename_notice(*data, old_path, new_path)) {
            return FALSE;
        }
        if (core::paths_equal(old_path, new_path) ||
            core::normalize_path(old_path) != old_path ||
            core::normalize_path(new_path) != new_path) {
            // A malformed or non-canonical notice must not rewrite local state.
            return TRUE;
        }
        std::vector<std::pair<std::wstring, std::wstring>> renames;
        renames.emplace_back(std::move(old_path), std::move(new_path));
        remap_renamed_paths(renames, false);
        return TRUE;
    }

    case WM_QUERYENDSESSION:
        // Windows asks every top-level window before sign-out or shutdown. In
        // that path the process can be terminated without a WM_CLOSE, so the
        // session and window geometry are saved here before answering yes.
        save_settings();
        return TRUE;

    case WM_ENDSESSION:
        if (wparam != FALSE) {
            save_settings();
        }
        return 0;

    case WM_CLOSE:
        save_settings();
        DestroyWindow(window_);
        return 0;

    case WM_DESTROY:
        KillTimer(window_, kCaretTimerId);
        KillTimer(window_, kMetricsTimerId);
        KillTimer(window_, kStatusTimerId);
        KillTimer(window_, kDropRefreshTimerId);
        KillTimer(window_, kDrivesRefreshTimerId);
        KillTimer(window_, kSpringOpenTimerId);
        KillTimer(window_, kSearchTimerId);
        KillTimer(window_, kWatchTimerId);
        KillTimer(window_, kSecondaryWatchTimerId);
        KillTimer(window_, kTooltipTimerId);
        if (watcher_) {
            watcher_->Stop();
        }
        if (secondary_watcher_) {
            secondary_watcher_->Stop();
        }
        if (secondary_loader_) {
            secondary_loader_->Stop();
            secondary_loader_.reset();
        }
        if (preview_loader_) {
            preview_loader_->Stop();
            preview_loader_.reset();
        }
        quick_look_.Hide();
        cancel_drag_candidate();
        if (drop_registered_) {
            platform::revoke_file_drop_target(window_);
            drop_registered_ = false;
        }
        for (TabState& tab : tabs_) {
            if (tab.loader) {
                tab.loader->Stop();
                tab.loader.reset();
            }
        }
        tabs_.clear();
        accessibility_.reset();
        initialized_ = false;
        renderer_.Shutdown();
        window_ = nullptr;
        PostQuitMessage(0);
        return 0;

    case WM_NCDESTROY:
        SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
        return DefWindowProcW(window_, message, wparam, lparam);

    default:
        return DefWindowProcW(window_, message, wparam, lparam);
    }
}

} // namespace uf::app
