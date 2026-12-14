#pragma once

#include "core/filesystem/rename_history.h"
#include "core/navigation/navigation_history.h"
#include "core/storage/settings.h"
#include "platform/windows/accessibility.h"
#include "platform/windows/drives.h"
#include "platform/windows/known_folders.h"
#include "platform/windows/process_metrics.h"
#include "services/directory_loader.h"
#include "services/directory_watcher.h"
#include "services/network_discovery.h"
#include "services/preview_loader.h"
#include "services/thumbnail_loader.h"
#include "ui/components/popup_menu.h"
#include "ui/components/quick_look.h"
#include "ui/components/sidebar.h"
#include "ui/components/status_bar.h"
#include "ui/components/tab_strip.h"
#include "ui/components/title_bar.h"
#include "ui/components/toolbar.h"
#include "ui/rendering/renderer.h"
#include "ui/theme/theme.h"
#include "ui/views/file_list_view.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace uf::app {

class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    bool Create(HINSTANCE instance, std::wstring initial_path, int show_command,
                bool child_window, std::wstring& error);
    int Run();

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

private:
    enum class FocusArea {
        Tabs,
        Path,
        Sidebar,
        List,
    };

    /// A window can show a second folder pane next to the primary one. The
    /// active pane receives keyboard input and every file action.
    enum class Pane {
        Primary,
        Secondary,
    };

    struct TabState {
        std::wstring path;
        core::NavigationHistory history;
        ui::FileListView::Snapshot view;
        std::unique_ptr<services::DirectoryLoader> loader;
        std::uint64_t token = 0;
        bool loading = false;
        std::uint64_t free_bytes = 0;
        std::uint64_t total_bytes = 0;
        bool has_free_space = false;
        std::wstring pending_select_name;
        std::wstring pending_rename_name;
        std::wstring search_query;
        std::wstring search_root;
        bool search_active = false;
        bool search_running = false;
    
    };

    struct ClosedTab {
        std::wstring path;
        core::NavigationHistory history;
    };

    static constexpr UINT kDirectoryMessage = WM_APP + 1;
    static constexpr UINT kDirectoryChangedMessage = WM_APP + 2;
    static constexpr UINT kSecondaryDirectoryChangedMessage = WM_APP + 3;
    static constexpr UINT kPreviewReadyMessage = WM_APP + 4;
    static constexpr UINT kThumbnailMessage = WM_APP + 5;
    static constexpr UINT kNetworkMessage = WM_APP + 6;
    static constexpr UINT kCompletionMessage = WM_APP + 8;
    static constexpr UINT kAccessibilityMessage = platform::kAccessibilityMessage;

    LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

    bool initialize(std::wstring& error);
    void initialize_callbacks();
    void initialize_sidebar();
    void initialize_drag_drop();
    void initialize_accessibility();
    std::wstring resolve_initial_path() const;

    void layout();
    void paint();
    ui::StatusInfo build_status_info() const;
    void update_toolbar();
    void update_window_title();
    void show_system_menu(int screen_x, int screen_y);
    void apply_theme();
    [[nodiscard]] bool use_light_theme() const;

    void navigate_to(std::wstring path, bool add_history);
    void navigate_primary_to(std::wstring path, bool add_history);
    void navigate_secondary_to(std::wstring path, bool add_history);
    void toggle_split();
    void set_split_visible(bool visible, bool announce, bool persist);
    void toggle_sidebar();
    void resize_sidebar_to(float width);
    void restore_split_view();
    void apply_folder_view(ui::FileListView& list, const std::wstring& path);
    void remember_folder_view(const std::wstring& path,
                              const ui::FileListView::ColumnWidths& widths);
    void start_load(bool keep_listing);
    void start_load_secondary(bool keep_listing);
    void on_secondary_result();

    void on_selection_changed(Pane pane);
    void open_quick_look();
    void close_quick_look();
    void update_quick_look();
    void activate_quick_look();

    void go_back();
    void go_forward();
    void go_up();
    void refresh();
    void go_back(Pane pane);
    void go_forward(Pane pane);
    void go_up(Pane pane);
    void refresh_pane(Pane pane);
    void sort_by(Pane pane, core::SortKey key);
    void apply_sort_change(Pane pane);
    /// Applies the shared sort to both panes so the header checkmarks and the
    /// visible row order never disagree in split view.
    void apply_sort_to_all();
    void apply_filter(Pane pane, std::wstring filter);
    void begin_search();
    void end_search(bool reload);
    void start_search(std::wstring query);
    void configure_list_callbacks(ui::FileListView& list, Pane pane);
    void paint_pane_header(Pane pane);
    void set_focused_pane(Pane pane);
    [[nodiscard]] Pane focused_pane() const;
    [[nodiscard]] ui::FileListView& list_for(Pane pane);
    [[nodiscard]] const ui::FileListView& list_for(Pane pane) const;
    [[nodiscard]] std::wstring& path_for(Pane pane);
    [[nodiscard]] const std::wstring& path_for(Pane pane) const;
    [[nodiscard]] core::NavigationHistory& history_for(Pane pane);
    [[nodiscard]] bool loading_for(Pane pane) const;

    void create_new_tab();
    void open_new_window(const std::wstring& folder);
    void open_in_new_tab(const std::wstring& path);
    /// Shows the second pane and opens `path` there, leaving the primary pane
    /// on its current folder.
    void open_in_split_view(const std::wstring& path);
    void reopen_closed_tab();
    void activate_tab(std::size_t index, bool save_current);
    void close_tab(std::size_t index);
    void move_tab(std::size_t from, std::size_t to);
    void switch_tab(int direction);
    void store_active_tab();
    void update_tab_strip();
    [[nodiscard]] services::DirectoryLoader* active_loader();
    [[nodiscard]] std::wstring tab_title(const std::wstring& path) const;

    void on_directory_result();
    /// Asks the completion worker for the folders that continue the address
    /// editor's current text; every keystroke supersedes the previous request.
    void request_path_completion();
    void on_completion_result();
    void copy_selected_paths(Pane pane);
    void copy_selection(Pane pane, bool move);
    /// Asks for a destination folder and copies or moves the selection there,
    /// without going through the clipboard.
    void copy_or_move_selection_to(Pane pane, bool move);
    void paste_clipboard(Pane pane);
    /// Pastes the shell file clipboard into `destination`, which may be the
    /// current folder, another folder or a folder inside an open archive.
    void paste_clipboard_to(Pane pane, std::wstring destination);
    void delete_selection(Pane pane, bool permanent);
    void begin_rename();
    void create_folder(Pane pane);
    void create_text_file(Pane pane);
    void create_item_in_archive(Pane pane, bool directory);
    void compress_selection(Pane pane);
    void create_shortcut_for_entry(Pane pane, const core::FileEntry& entry);
    void extract_zip_entry(Pane pane, const core::FileEntry& entry);
    void extract_archive_to_new_folder(const std::wstring& archive, Pane pane);
    void extract_archive_to_chosen_folder(const std::wstring& archive,
                                          const std::wstring& source, Pane pane);
    void extract_archive_selection(Pane pane);
    void extract_archive_selection_to_chosen_folder(Pane pane);
    void extract_current_archive(Pane pane);
    [[nodiscard]] bool pane_in_archive(Pane pane) const;
    [[nodiscard]] bool search_active_for(Pane pane) const;
    void rename_entry(Pane pane, const core::FileEntry& entry, const std::wstring& new_name);
    void batch_rename_entries(Pane pane, const std::vector<const core::FileEntry*>& entries,
                              const std::wstring& base, const std::wstring& anchor_name);
    void undo_rename();
    void redo_rename();
    bool apply_rename_record(const core::RenameRecord& record, bool undo, std::wstring& error);
    void refresh_after_rename_record(const std::wstring& folder, const std::wstring& select_name);
    /// Rewrites every place that remembers a folder path after a rename:
    /// open tabs, both histories, inactive tab snapshots, closed tabs, split
    /// view, favorites and the rename undo history. When `origin` is true the
    /// rename is also sent to every other Unforgettable window, which applies
    /// the same remap without rebroadcasting it.
    void remap_renamed_paths(
        const std::vector<std::pair<std::wstring, std::wstring>>& renames,
        bool origin = true);
    void on_file_operation_finished(WPARAM operation_id, LPARAM result);
    void on_archive_edit_opened(WPARAM edit_id, LPARAM result);
    void on_archive_edit_saved(WPARAM edit_id, LPARAM result);
    void open_entry(Pane pane, const core::FileEntry& entry);

    std::wstring drop_target_at(POINT screen);
    void on_drop_hover(const std::wstring& destination);
    void on_files_dropped(std::vector<std::wstring> sources, const std::wstring& destination,
                          bool move);
    void start_drag_from_list();
    void cancel_drag_candidate();

    void show_settings_menu();
    void show_context_menu(D2D1_POINT_2F anchor);
    void open_context_menu_from_keyboard();
    void show_background_menu(Pane pane, D2D1_POINT_2F anchor);
    void show_header_menu(Pane pane, D2D1_POINT_2F anchor);
    void show_history_menu(Pane pane, bool forward, D2D1_POINT_2F anchor);
    void show_hidden_crumbs_menu(D2D1_RECT_F crumb_rect);
    void open_terminal(const std::wstring& path);
    void show_sidebar_menu(const std::wstring& path, D2D1_POINT_2F anchor);
    void show_tab_menu(std::size_t index, D2D1_POINT_2F anchor);
    void show_network_menu(D2D1_POINT_2F anchor);
    void show_popup(std::vector<ui::MenuItem> items, D2D1_POINT_2F anchor,
                    bool align_right = false, std::wstring heading = {},
                    std::wstring footer = {});
    /// Republishes the accessibility snapshot when a popup is shown, replaced
    /// or closed, so clients see the menu without waiting for a repaint.
    void sync_popup_accessibility();
    void refresh_network_scan();
    bool drain_network_results();
    void add_favorite(const std::wstring& path);
    void remove_favorite(const std::wstring& path);
    [[nodiscard]] bool is_favorite(const std::wstring& path) const;
    void handle_command(int command);
    void save_settings();
    void show_status_message(std::wstring message);

    void handle_mouse_move(float x, float y);
    void update_tooltip(float x, float y);
    void hide_tooltip();
    [[nodiscard]] std::wstring hover_hint_at(float x, float y) const;
    [[nodiscard]] D2D1_RECT_F tooltip_bounds() const;
    void paint_tooltip();
    void handle_mouse_down(float x, float y, ui::Modifiers modifiers);
    void handle_mouse_up(float x, float y);
    void handle_middle_click(float x, float y);
    void handle_right_click(float x, float y);
    void handle_mouse_wheel(float x, float y, float delta);
    void handle_key_down(UINT key, ui::Modifiers modifiers);
    void handle_sys_key_down(UINT key, ui::Modifiers modifiers);
    void handle_editing_changed(bool editing);
    /// Moves keyboard focus to another region for Tab and Shift+Tab traversal.
    void set_focus_area(FocusArea area);
    void cycle_focus(bool backwards);
    void ensure_list_keyboard_selection();
    [[nodiscard]] std::wstring focus_accessibility_id() const;
    void notify_accessibility_focus();

    void invalidate_all();
    void invalidate_status();
    [[nodiscard]] D2D1_POINT_2F client_to_dip(LPARAM lparam) const;
    [[nodiscard]] D2D1_POINT_2F screen_to_dip(LPARAM lparam) const;
    [[nodiscard]] float dip_scale() const;

    [[nodiscard]] platform::AccessibilityNode build_accessibility_tree() const;
    void accessibility_action(const std::wstring& id, platform::AccessibilityAction action,
                              const std::wstring& value);
    void notify_accessibility_structure(std::wstring_view id);
    void notify_accessibility_name(std::wstring_view id, std::wstring name);
    void notify_accessibility_value(std::wstring_view id, std::wstring value);
    void notify_accessibility_live_region(std::wstring_view id);
    void notify_suggestion_selection();
    void invalidate_accessibility();
    [[nodiscard]] RECT accessibility_bounds(D2D1_RECT_F bounds) const;
    [[nodiscard]] std::wstring accessibility_entry_id(Pane pane, std::size_t row,
                                                      std::wstring_view name) const;

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    bool active_ = true;
    bool initialized_ = false;
    bool painting_ = false;
    bool tracking_mouse_ = false;
    bool nc_tracking_mouse_ = false;
    bool caret_visible_ = true;
    FocusArea focus_ = FocusArea::List;
    DWORD ui_thread_id_ = 0;

    ui::Renderer renderer_;
    ui::Theme theme_;
    ui::TitleBar title_bar_;
    ui::TabStrip tab_strip_;
    ui::Toolbar toolbar_;
    ui::Sidebar sidebar_;
    ui::FileListView file_list_;
    ui::FileListView secondary_list_;
    ui::StatusBar status_bar_;
    ui::PopupMenu popup_;
    ui::QuickLook quick_look_;

    core::AppSettings settings_;
    std::wstring settings_path_;
    bool persist_session_ = true;
    std::wstring initial_path_;
    std::vector<TabState> tabs_;
    std::vector<std::wstring> accessibility_tab_titles_;
    bool accessibility_filter_visible_ = false;
    bool accessibility_overflow_visible_ = false;
    std::vector<ClosedTab> closed_tabs_;
    std::size_t active_tab_ = 0;
    core::NavigationHistory history_;
    core::RenameHistory rename_history_;
    std::wstring current_path_;
    std::unique_ptr<services::DirectoryWatcher> watcher_;
    std::unique_ptr<services::PreviewLoader> preview_loader_;
    std::unique_ptr<services::ThumbnailLoader> thumbnail_loader_;
    std::unique_ptr<services::NetworkDiscovery> network_discovery_;
    std::uint64_t preview_generation_ = 0;
    std::shared_ptr<platform::AccessibilityProvider> accessibility_;

    bool split_visible_ = false;
    Pane active_pane_ = Pane::Primary;
    float split_ratio_ = 0.5f;
    bool split_dragging_ = false;
    bool split_hovered_ = false;
    bool sidebar_visible_ = true;
    /// 0 keeps the automatic width; a drag stores the chosen width in DIPs.
    int sidebar_width_dip_ = 0;
    bool sidebar_dragging_ = false;
    bool sidebar_hovered_ = false;
    D2D1_RECT_F sidebar_divider_rect_{};
    bool quick_look_click_ = false;
    bool accessibility_menu_open_ = false;
    D2D1_RECT_F primary_pane_bar_{};
    D2D1_RECT_F secondary_pane_bar_{};
    D2D1_RECT_F split_divider_rect_{};
    std::wstring secondary_path_;
    core::NavigationHistory secondary_history_;
    std::unique_ptr<services::DirectoryLoader> secondary_loader_;
    std::unique_ptr<services::DirectoryWatcher> secondary_watcher_;
    std::unique_ptr<services::DirectoryLoader> completion_loader_;
    std::uint64_t completion_token_ = 0;
    std::wstring completion_text_;
    std::uint64_t secondary_token_ = 0;
    bool secondary_loading_ = false;
    bool secondary_preserve_selection_on_result_ = false;
    std::uint64_t secondary_free_bytes_ = 0;
    std::uint64_t secondary_total_bytes_ = 0;
    bool secondary_has_free_space_ = false;
    std::wstring secondary_pending_select_name_;
    std::wstring secondary_pending_rename_name_;

    core::SortSpec sort_;
    std::vector<platform::UserPlace> places_;
    std::vector<platform::DriveInfo> drives_;
    std::vector<platform::NetworkServer> network_servers_;
    std::vector<std::wstring> network_menu_paths_;
    std::vector<std::wstring> hidden_crumb_paths_;
    std::vector<std::size_t> history_menu_indices_;
    std::size_t tab_menu_index_ = 0;
    bool network_scan_running_ = true;
    platform::ProcessMetrics metrics_;

    bool loading_ = false;
    bool preserve_selection_on_result_ = false;
    std::uint64_t free_bytes_ = 0;
    std::uint64_t total_bytes_ = 0;
    bool has_free_space_ = false;

    std::vector<const core::FileEntry*> context_entries_;
    D2D1_POINT_2F context_anchor_{};
    Pane context_pane_ = Pane::Primary;
    std::wstring context_base_path_;
    std::wstring context_open_parent_;
    std::wstring context_open_name_;
    std::wstring sidebar_context_path_;
    std::wstring status_message_;
    std::wstring hover_hint_;
    std::wstring tooltip_text_;
    D2D1_POINT_2F tooltip_anchor_{};
    bool tooltip_visible_ = false;
    std::wstring pending_select_name_;
    std::wstring pending_rename_name_;
    std::unordered_map<UINT_PTR, std::wstring> active_operations_;
    /// Old and new virtual paths of an archive rename, applied when the
    /// background rewrite reports success.
    std::unordered_map<UINT_PTR, std::pair<std::wstring, std::wstring>>
        renamed_operation_paths_;
    /// Clipboard sequence captured when a cut-paste move starts, so a
    /// successful move clears the clipboard only if it still holds those items.
    std::unordered_map<UINT_PTR, DWORD> move_clipboard_sequences_;
    std::unordered_map<UINT_PTR, std::wstring> active_edits_;
    UINT_PTR next_operation_id_ = 1;

    bool drop_registered_ = false;
    bool drag_pending_ = false;
    D2D1_POINT_2F drag_origin_{};
    std::vector<std::wstring> drag_paths_;
    std::wstring drop_destination_;
    int drop_tab_index_ = -1;
    std::wstring drop_folder_path_;
    Pane drop_folder_pane_ = Pane::Primary;
    std::wstring spring_open_path_;
    Pane spring_open_pane_ = Pane::Primary;
};

} // namespace uf::app
