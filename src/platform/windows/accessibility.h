#pragma once

#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <uiautomationclient.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace uf::platform {

/// Window message the provider uses to run accessibility work on the UI thread.
/// A zero lparam asks the host to rebuild a snapshot that went stale while no
/// client was listening; any other lparam carries an action request.
inline constexpr UINT kAccessibilityMessage = WM_APP + 7;

/// One element of the custom-rendered interface, described to UI Automation.
/// Coordinates are physical screen pixels, because the window is per-monitor
/// DPI aware and UIA clients draw focus rectangles around these rectangles.
struct AccessibilityNode {
    std::wstring id;
    std::wstring name;
    std::wstring help;
    std::wstring value;
    /// Read by assistive technology as ItemStatus, e.g. the active sort
    /// direction of a column or the sort order of the whole list.
    std::wstring item_status;
    CONTROLTYPEID control_type = UIA_PaneControlTypeId;
    RECT bounds{};
    int position_in_set = 0;
    int size_of_set = 0;
    bool enabled = true;
    bool focusable = false;
    bool selected = false;
    bool focused = false;
    bool offscreen = false;
    bool invokable = false;
    bool selectable = false;
    bool editable = false;
    bool multi_select = false;
    bool selection_required = false;
    /// Checkable menu items publish TogglePattern with their current state.
    bool toggleable = false;
    bool toggled = false;
    /// Status text that receives live-region announcements publishes a polite
    /// LiveSetting and raises LiveRegionChanged whenever it updates.
    bool live_region = false;
    /// Containers that publish the ScrollPattern set this even when their
    /// content currently fits, so clients can query the axis state.
    bool scrollable = false;
    bool vertically_scrollable = false;
    double vertical_scroll_percent = -1.0;
    double vertical_view_size = 100.0;
    /// Items inside a scrolling container that can bring themselves into view.
    bool scroll_item = false;
    /// The file list publishes a grid: a row count, the number of visible
    /// columns, and each row's position and span.
    bool grid = false;
    int grid_row_count = 0;
    int grid_column_count = 0;
    bool grid_item = false;
    int grid_item_row = 0;
    int grid_item_column = 0;
    int grid_item_row_span = 1;
    int grid_item_column_span = 1;
    std::vector<AccessibilityNode> children;
};

enum class AccessibilityAction {
    Invoke,
    Select,
    AddToSelection,
    RemoveFromSelection,
    Focus,
    SetValue,
    Scroll,
    SetScrollPercent,
    ScrollIntoView,
    Toggle,
};

/// Owns the UI Automation root provider for one window. The tree is built on
/// the window's UI thread and published as an immutable snapshot, so UI
/// Automation client threads can query it without touching live UI state.
/// Call Invalidate and the Notify methods from the UI thread whenever the
/// interface changes.
class AccessibilityProvider {
public:
    virtual ~AccessibilityProvider() = default;

    [[nodiscard]] virtual IRawElementProviderSimple* Root() = 0;
    virtual void Invalidate() = 0;

    virtual void NotifyStructureChanged(std::wstring_view node_id) = 0;
    /// Updates a selection container without rebuilding the whole tree. Use it
    /// for long lists, where rebuilding on every keystroke would copy every row.
    virtual void NotifySelectionChanged(std::wstring_view node_id,
                                        std::vector<std::wstring> selected_ids,
                                        std::optional<std::wstring> focused_id) = 0;
    virtual void NotifyFocusChanged(std::wstring_view node_id) = 0;
    virtual void NotifyNameChanged(std::wstring_view node_id, std::wstring name) = 0;
    virtual void NotifyValueChanged(std::wstring_view node_id, std::wstring value) = 0;
    /// Announces the current name of a node marked with `live_region`.
    virtual void NotifyLiveRegionChanged(std::wstring_view node_id) = 0;
};

std::shared_ptr<AccessibilityProvider> CreateAccessibilityProvider(
    HWND window, std::function<AccessibilityNode()> build_tree,
    std::function<void(const std::wstring&, AccessibilityAction, const std::wstring&)> action);

} // namespace uf::platform
