#include "platform/windows/accessibility.h"

#include <ole2.h>
#include <oleauto.h>
#include <uiautomationclient.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace uf::platform {
namespace {

bool contains(const RECT& rect, double x, double y) {
    return x >= static_cast<double>(rect.left) && x < static_cast<double>(rect.right) &&
           y >= static_cast<double>(rect.top) && y < static_cast<double>(rect.bottom);
}

bool intersects(const RECT& first, const RECT& second) {
    RECT result{};
    return IntersectRect(&result, &first, &second) != FALSE;
}

void set_bool(VARIANT& value, bool flag) {
    VariantInit(&value);
    value.vt = VT_BOOL;
    value.boolVal = flag ? VARIANT_TRUE : VARIANT_FALSE;
}

void set_int(VARIANT& value, int number) {
    VariantInit(&value);
    value.vt = VT_I4;
    value.lVal = number;
}

void set_string(VARIANT& value, std::wstring_view text) {
    VariantInit(&value);
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
}

using Tree = std::shared_ptr<const AccessibilityNode>;

struct Host;

class Element final : public IRawElementProviderSimple,
                      public IRawElementProviderFragment,
                      public IRawElementProviderFragmentRoot,
                      public IInvokeProvider,
                      public ISelectionProvider,
                      public ISelectionItemProvider,
                      public IValueProvider,
                      public IScrollProvider,
                      public IScrollItemProvider,
                      public IToggleProvider,
                      public IGridProvider,
                      public IGridItemProvider {
public:
    Element(std::shared_ptr<Host> host, std::vector<std::size_t> path, std::wstring id)
        : host_(std::move(host)), path_(std::move(path)), id_(std::move(id)) {}

    Element(const Element&) = delete;
    Element& operator=(const Element&) = delete;

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override {
        return references_.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = references_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* options) override;
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(
        IRawElementProviderSimple** provider) override;
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern,
                                                 IUnknown** provider) override;
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT* value) override;

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction,
                                       IRawElementProviderFragment** provider) override;
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** runtime_id) override;
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* rectangle) override;
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** roots) override;
    HRESULT STDMETHODCALLTYPE SetFocus() override;
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(
        IRawElementProviderFragmentRoot** root) override;

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(
        double x, double y, IRawElementProviderFragment** provider) override;
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** provider) override;

    // IInvokeProvider
    HRESULT STDMETHODCALLTYPE Invoke() override;

    // ISelectionProvider
    HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY** selection) override;
    HRESULT STDMETHODCALLTYPE get_CanSelectMultiple(BOOL* value) override;
    HRESULT STDMETHODCALLTYPE get_IsSelectionRequired(BOOL* value) override;

    // ISelectionItemProvider
    HRESULT STDMETHODCALLTYPE Select() override;
    HRESULT STDMETHODCALLTYPE AddToSelection() override;
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override;
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* value) override;
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(
        IRawElementProviderSimple** container) override;

    // IValueProvider
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) override;
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* value) override;
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* value) override;

    // IScrollProvider
    HRESULT STDMETHODCALLTYPE Scroll(ScrollAmount horizontal_amount,
                                     ScrollAmount vertical_amount) override;
    HRESULT STDMETHODCALLTYPE SetScrollPercent(double horizontal_percent,
                                               double vertical_percent) override;
    HRESULT STDMETHODCALLTYPE get_HorizontallyScrollable(BOOL* value) override;
    HRESULT STDMETHODCALLTYPE get_VerticallyScrollable(BOOL* value) override;
    HRESULT STDMETHODCALLTYPE get_HorizontalScrollPercent(double* value) override;
    HRESULT STDMETHODCALLTYPE get_VerticalScrollPercent(double* value) override;
    HRESULT STDMETHODCALLTYPE get_HorizontalViewSize(double* value) override;
    HRESULT STDMETHODCALLTYPE get_VerticalViewSize(double* value) override;

    // IScrollItemProvider
    HRESULT STDMETHODCALLTYPE ScrollIntoView() override;

    // IToggleProvider
    HRESULT STDMETHODCALLTYPE Toggle() override;
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* value) override;

    // IGridProvider
    HRESULT STDMETHODCALLTYPE GetItem(int row, int column,
                                      IRawElementProviderSimple** item) override;
    HRESULT STDMETHODCALLTYPE get_RowCount(int* value) override;
    HRESULT STDMETHODCALLTYPE get_ColumnCount(int* value) override;

    // IGridItemProvider
    HRESULT STDMETHODCALLTYPE get_Row(int* value) override;
    HRESULT STDMETHODCALLTYPE get_Column(int* value) override;
    HRESULT STDMETHODCALLTYPE get_RowSpan(int* value) override;
    HRESULT STDMETHODCALLTYPE get_ColumnSpan(int* value) override;
    HRESULT STDMETHODCALLTYPE get_ContainingGrid(IRawElementProviderSimple** grid) override;

private:
    struct Resolved {
        Tree tree;
        std::vector<std::size_t> path;
        const AccessibilityNode* node = nullptr;
    };

    Resolved resolve() const;
    HRESULT run(AccessibilityAction action, std::wstring value = {}) const;
    ComPtr<Element> child_at(const Tree& tree, std::vector<std::size_t> path) const;
    ComPtr<Element> sibling(int direction) const;
    bool is_root() const noexcept {
        return path_.empty();
    }

    std::atomic<ULONG> references_{ 1 };
    std::shared_ptr<Host> host_;
    std::vector<std::size_t> path_;
    std::wstring id_;
};

/// Records the nearest selectable ancestor for every selectable node, so a
/// dynamic selection can answer IsSelected and GetSelection without a rebuild.
void index_selection_members(const AccessibilityNode& node,
                             std::unordered_map<std::wstring, std::wstring>& parents) {
    for (const AccessibilityNode& child : node.children) {
        if (child.selectable) {
            parents.emplace(child.id, node.id);
        }
        index_selection_members(child, parents);
    }
}

struct NodeOverride {
    std::optional<std::wstring> name;
    std::optional<std::wstring> value;
};

struct Host {
    std::atomic<HWND> window{ nullptr };
    DWORD ui_thread_id = 0;
    std::function<AccessibilityNode()> build;
    std::function<void(const std::wstring&, AccessibilityAction, const std::wstring&)> action;
    std::atomic<Element*> root{ nullptr };
    std::atomic<bool> dirty{ true };
    mutable std::atomic<bool> refresh_pending{ false };

    std::shared_ptr<const AccessibilityNode> snapshot() const {
        if (dirty.load(std::memory_order_relaxed)) {
            request_refresh();
        }
        std::lock_guard<std::mutex> lock(mutex);
        return tree;
    }

    /// Asks the UI thread to publish a fresh tree. Reading a stale snapshot from
    /// a UI Automation thread never blocks; the client sees the previous tree
    /// for one message turn and the next read sees the rebuild.
    void request_refresh() const {
        if (refresh_pending.exchange(true)) {
            return;
        }
        const HWND host_window = window.load();
        if (host_window == nullptr ||
            PostMessageW(host_window, kAccessibilityMessage, 0, 0) == FALSE) {
            refresh_pending.store(false);
        }
    }

    std::function<AccessibilityNode()> take_build() const {
        std::lock_guard<std::mutex> lock(mutex);
        return build;
    }

    std::function<void(const std::wstring&, AccessibilityAction, const std::wstring&)>
    take_action() const {
        std::lock_guard<std::mutex> lock(mutex);
        return action;
    }

    void clear_callbacks() {
        std::lock_guard<std::mutex> lock(mutex);
        build = nullptr;
        action = nullptr;
        window = nullptr;
        root.store(nullptr);
    }

    /// Rebuilds the immutable snapshot. Only call this on the UI thread: the tree
    /// is built from live window state that UI Automation threads must never read.
    void rebuild() {
        const std::function<AccessibilityNode()> builder = take_build();
        if (!builder) {
            return;
        }
        auto next = std::make_shared<AccessibilityNode>(builder());
        if (next->id.empty()) {
            next->id = L"root";
            next->control_type = UIA_WindowControlTypeId;
        }
        std::unordered_map<std::wstring, std::wstring> parents;
        index_selection_members(*next, parents);
        {
            std::lock_guard<std::mutex> lock(mutex);
            tree = std::move(next);
            selection_parents = std::move(parents);
            selections.clear();
            overrides.clear();
            focused_id.clear();
            has_focus_override = false;
        }
        dirty.store(false, std::memory_order_release);
        refresh_pending.store(false);
    }

    /// Rebuilds the snapshot when called from the UI thread. Reads from UI
    /// Automation threads only ever see the immutable tree published here.
    void invalidate() {
        refresh_pending.store(false);
        if (GetCurrentThreadId() != ui_thread_id) {
            return;
        }
        if (UiaClientsAreListening() == FALSE) {
            // No assistive technology is running, so skip the expensive rebuild
            // and refresh the tree the moment a client asks for it.
            dirty.store(true, std::memory_order_release);
            return;
        }
        rebuild();
    }

    /// Rebuilds a tree invalidated while no client was listening. Call it from
    /// the UI thread, before a newly attached client reads the provider.
    void refresh_if_dirty() {
        if (GetCurrentThreadId() != ui_thread_id || !dirty.load(std::memory_order_acquire)) {
            return;
        }
        rebuild();
    }

    /// Replaces the selection of one container without rebuilding the tree.
    /// Selected rows keep being described by the existing immutable snapshot.
    void set_selection(const std::wstring& container, std::vector<std::wstring> ids) {
        std::unordered_set<std::wstring> selected;
        selected.reserve(ids.size());
        for (std::wstring& id : ids) {
            selected.insert(std::move(id));
        }
        auto next =
            std::make_shared<const std::unordered_set<std::wstring>>(std::move(selected));
        std::lock_guard<std::mutex> lock(mutex);
        selections[container] = std::move(next);
    }

    std::shared_ptr<const std::unordered_set<std::wstring>> selection_for(
        const std::wstring& container) const {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = selections.find(container);
        return found != selections.end() ? found->second : nullptr;
    }

    bool is_selected(const std::wstring& id, bool fallback) const {
        std::lock_guard<std::mutex> lock(mutex);
        const auto member = selection_parents.find(id);
        if (member == selection_parents.end()) {
            return fallback;
        }
        const auto container = selections.find(member->second);
        if (container == selections.end()) {
            return fallback;
        }
        return container->second->contains(id);
    }

    void set_focused(std::wstring id) {
        std::lock_guard<std::mutex> lock(mutex);
        focused_id = std::move(id);
        has_focus_override = true;
    }

    bool focus_override(std::wstring& id) const {
        std::lock_guard<std::mutex> lock(mutex);
        if (!has_focus_override) {
            return false;
        }
        id = focused_id;
        return true;
    }

    bool is_focused(const std::wstring& id, bool fallback) const {
        std::lock_guard<std::mutex> lock(mutex);
        if (!has_focus_override) {
            return fallback;
        }
        return focused_id == id;
    }

    /// Applies a name or value that changed without a structural rebuild. The
    /// override lives alongside the immutable tree and is cleared whenever a
    /// fresh tree is published, because the builder then reads the live state.
    bool set_name(const std::wstring& id, std::wstring name) {
        std::lock_guard<std::mutex> lock(mutex);
        NodeOverride& entry = overrides[id];
        if (entry.name && *entry.name == name) {
            return false;
        }
        entry.name = std::move(name);
        return true;
    }

    bool set_value(const std::wstring& id, std::wstring value) {
        std::lock_guard<std::mutex> lock(mutex);
        NodeOverride& entry = overrides[id];
        if (entry.value && *entry.value == value) {
            return false;
        }
        entry.value = std::move(value);
        return true;
    }

    std::optional<std::wstring> name_for(const std::wstring& id) const {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = overrides.find(id);
        return found != overrides.end() ? found->second.name : std::nullopt;
    }

    std::optional<std::wstring> value_for(const std::wstring& id) const {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = overrides.find(id);
        return found != overrides.end() ? found->second.value : std::nullopt;
    }

    mutable std::mutex mutex;
    Tree tree;
    std::unordered_map<std::wstring, std::wstring> selection_parents;
    std::unordered_map<std::wstring, std::shared_ptr<const std::unordered_set<std::wstring>>>
        selections;
    std::unordered_map<std::wstring, NodeOverride> overrides;
    std::wstring focused_id;
    bool has_focus_override = false;
};

std::uint32_t stable_hash(std::wstring_view text) {
    std::uint32_t hash = 2166136261U;
    for (const wchar_t character : text) {
        hash ^= static_cast<std::uint32_t>(character);
        hash *= 16777619U;
    }
    return hash;
}

const AccessibilityNode* descend(const AccessibilityNode& root,
                                 const std::vector<std::size_t>& path) {
    const AccessibilityNode* node = &root;
    for (const std::size_t index : path) {
        if (index >= node->children.size()) {
            return nullptr;
        }
        node = &node->children[index];
    }
    return node;
}

const AccessibilityNode* find_node(const AccessibilityNode& node, std::wstring_view id,
                                   std::vector<std::size_t>& path,
                                   std::vector<std::size_t>* found_path) {
    if (node.id == id) {
        if (found_path != nullptr) {
            *found_path = path;
        }
        return &node;
    }
    for (std::size_t index = 0; index < node.children.size(); ++index) {
        path.push_back(index);
        const AccessibilityNode* found = find_node(node.children[index], id, path, found_path);
        if (found != nullptr) {
            return found;
        }
        path.pop_back();
    }
    return nullptr;
}

ComPtr<Element> make_element(const std::shared_ptr<Host>& host, std::vector<std::size_t> path,
                             std::wstring id) {
    ComPtr<Element> element;
    element.Attach(new Element(std::move(host), std::move(path), std::move(id)));
    return element;
}

ComPtr<Element> element_for_id(const std::shared_ptr<Host>& host, std::wstring_view id) {
    const Tree tree = host->snapshot();
    if (tree == nullptr) {
        return nullptr;
    }
    if (id.empty() || id == tree->id) {
        std::vector<std::size_t> path;
        return make_element(host, std::move(path), tree->id);
    }
    std::vector<std::size_t> search_path;
    std::vector<std::size_t> found_path;
    const AccessibilityNode* found = find_node(*tree, id, search_path, &found_path);
    if (found == nullptr) {
        return nullptr;
    }
    return make_element(host, std::move(found_path), found->id);
}

void find_at_point(const AccessibilityNode& node, double x, double y,
                   std::vector<std::size_t>& path, std::vector<std::size_t>& best,
                   int& best_depth) {
    if (!contains(node.bounds, x, y)) {
        return;
    }
    if (static_cast<int>(path.size()) >= best_depth) {
        best = path;
        best_depth = static_cast<int>(path.size());
    }
    for (std::size_t index = 0; index < node.children.size(); ++index) {
        path.push_back(index);
        find_at_point(node.children[index], x, y, path, best, best_depth);
        path.pop_back();
    }
}

const AccessibilityNode* find_focused(const AccessibilityNode& node,
                                      std::vector<std::size_t>& path,
                                      std::vector<std::size_t>& found_path) {
    if (node.focused) {
        found_path = path;
        return &node;
    }
    for (std::size_t index = 0; index < node.children.size(); ++index) {
        path.push_back(index);
        const AccessibilityNode* found = find_focused(node.children[index], path, found_path);
        if (found != nullptr) {
            return found;
        }
        path.pop_back();
    }
    return nullptr;
}

bool pattern_is_available(const AccessibilityNode& node, PATTERNID pattern) {
    switch (pattern) {
    case UIA_InvokePatternId:
        return node.invokable;
    case UIA_SelectionPatternId:
        return node.control_type == UIA_ListControlTypeId ||
               node.control_type == UIA_DataGridControlTypeId ||
               node.control_type == UIA_TabControlTypeId;
    case UIA_SelectionItemPatternId:
        return node.selectable;
    case UIA_ValuePatternId:
        return node.editable;
    case UIA_ScrollPatternId:
        return node.scrollable;
    case UIA_ScrollItemPatternId:
        return node.scroll_item;
    case UIA_TogglePatternId:
        return node.toggleable;
    case UIA_GridPatternId:
        return node.grid;
    case UIA_GridItemPatternId:
        return node.grid_item;
    default:
        return false;
    }
}

} // namespace

Element::Resolved Element::resolve() const {
    Resolved resolved;
    resolved.tree = host_->snapshot();
    if (resolved.tree == nullptr) {
        return resolved;
    }
    if (path_.empty() && id_ == resolved.tree->id) {
        resolved.node = resolved.tree.get();
        return resolved;
    }
    const AccessibilityNode* node = descend(*resolved.tree, path_);
    if (node != nullptr && node->id == id_) {
        resolved.path = path_;
        resolved.node = node;
        return resolved;
    }
    std::vector<std::size_t> search_path;
    std::vector<std::size_t> found_path;
    const AccessibilityNode* found =
        find_node(*resolved.tree, id_, search_path, &found_path);
    if (found == nullptr) {
        return resolved;
    }
    resolved.path = std::move(found_path);
    resolved.node = found;
    return resolved;
}

HRESULT Element::run(AccessibilityAction action, std::wstring value) const {
    if (resolve().node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    const auto callback = host_->take_action();
    if (callback) {
        callback(id_, action, std::move(value));
    }
    return S_OK;
}

ComPtr<Element> Element::child_at(const Tree& tree, std::vector<std::size_t> path) const {
    if (tree == nullptr) {
        return nullptr;
    }
    const AccessibilityNode* node = descend(*tree, path);
    if (node == nullptr) {
        return nullptr;
    }
    return make_element(host_, std::move(path), node->id);
}

ComPtr<Element> Element::sibling(int direction) const {
    if (path_.empty()) {
        return nullptr;
    }
    const Tree tree = host_->snapshot();
    if (tree == nullptr) {
        return nullptr;
    }
    std::vector<std::size_t> parent_path(path_.begin(), path_.end() - 1);
    const AccessibilityNode* parent = descend(*tree, parent_path);
    if (parent == nullptr) {
        return nullptr;
    }
    const std::size_t index = path_.back();
    if (direction < 0) {
        if (index == 0) {
            return nullptr;
        }
        parent_path.push_back(index - 1);
    } else {
        if (index + 1 >= parent->children.size()) {
            return nullptr;
        }
        parent_path.push_back(index + 1);
    }
    return child_at(tree, std::move(parent_path));
}

HRESULT Element::QueryInterface(REFIID iid, void** object) {
    if (object == nullptr) {
        return E_INVALIDARG;
    }
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IRawElementProviderSimple) {
        *object = static_cast<IRawElementProviderSimple*>(this);
    } else if (iid == IID_IRawElementProviderFragment) {
        *object = static_cast<IRawElementProviderFragment*>(this);
    } else if (iid == IID_IRawElementProviderFragmentRoot && is_root()) {
        *object = static_cast<IRawElementProviderFragmentRoot*>(this);
    } else if (iid == IID_IInvokeProvider) {
        *object = static_cast<IInvokeProvider*>(this);
    } else if (iid == IID_ISelectionProvider) {
        *object = static_cast<ISelectionProvider*>(this);
    } else if (iid == IID_ISelectionItemProvider) {
        *object = static_cast<ISelectionItemProvider*>(this);
    } else if (iid == IID_IValueProvider) {
        *object = static_cast<IValueProvider*>(this);
    } else if (iid == IID_IScrollProvider) {
        *object = static_cast<IScrollProvider*>(this);
    } else if (iid == IID_IScrollItemProvider) {
        *object = static_cast<IScrollItemProvider*>(this);
    } else if (iid == IID_IToggleProvider) {
        *object = static_cast<IToggleProvider*>(this);
    } else if (iid == IID_IGridProvider) {
        *object = static_cast<IGridProvider*>(this);
    } else if (iid == IID_IGridItemProvider) {
        *object = static_cast<IGridItemProvider*>(this);
    } else {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

HRESULT Element::get_ProviderOptions(ProviderOptions* options) {
    if (options == nullptr) {
        return E_INVALIDARG;
    }
    *options = ProviderOptions_ServerSideProvider;
    return S_OK;
}

HRESULT Element::get_HostRawElementProvider(IRawElementProviderSimple** provider) {
    if (provider == nullptr) {
        return E_INVALIDARG;
    }
    *provider = nullptr;
    const HWND window = host_->window.load();
    if (!is_root() || window == nullptr) {
        return S_OK;
    }
    return UiaHostProviderFromHwnd(window, provider);
}

HRESULT Element::GetPatternProvider(PATTERNID pattern, IUnknown** provider) {
    if (provider == nullptr) {
        return E_INVALIDARG;
    }
    *provider = nullptr;
    const Resolved resolved = resolve();
    if (resolved.node == nullptr || !pattern_is_available(*resolved.node, pattern)) {
        return S_OK;
    }
    switch (pattern) {
    case UIA_InvokePatternId:
        *provider = static_cast<IInvokeProvider*>(this);
        break;
    case UIA_SelectionPatternId:
        *provider = static_cast<ISelectionProvider*>(this);
        break;
    case UIA_SelectionItemPatternId:
        *provider = static_cast<ISelectionItemProvider*>(this);
        break;
    case UIA_ValuePatternId:
        *provider = static_cast<IValueProvider*>(this);
        break;
    case UIA_ScrollPatternId:
        *provider = static_cast<IScrollProvider*>(this);
        break;
    case UIA_ScrollItemPatternId:
        *provider = static_cast<IScrollItemProvider*>(this);
        break;
    case UIA_TogglePatternId:
        *provider = static_cast<IToggleProvider*>(this);
        break;
    case UIA_GridPatternId:
        *provider = static_cast<IGridProvider*>(this);
        break;
    case UIA_GridItemPatternId:
        *provider = static_cast<IGridItemProvider*>(this);
        break;
    default:
        return S_OK;
    }
    AddRef();
    return S_OK;
}

HRESULT Element::GetPropertyValue(PROPERTYID property, VARIANT* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    VariantInit(value);
    const Resolved resolved = resolve();
    const AccessibilityNode* node = resolved.node;
    if (node == nullptr) {
        return S_OK;
    }

    switch (property) {
    case UIA_NamePropertyId:
        if (std::optional<std::wstring> name = host_->name_for(id_)) {
            set_string(*value, *name);
        } else {
            set_string(*value, node->name);
        }
        break;
    case UIA_HelpTextPropertyId:
        set_string(*value, node->help);
        break;
    case UIA_ItemStatusPropertyId:
        if (!node->item_status.empty()) {
            set_string(*value, node->item_status);
        }
        break;
    case UIA_AutomationIdPropertyId:
        set_string(*value, node->id);
        break;
    case UIA_ControlTypePropertyId:
        set_int(*value, static_cast<int>(node->control_type));
        break;
    case UIA_LocalizedControlTypePropertyId:
        set_string(*value, L"");
        break;
    case UIA_BoundingRectanglePropertyId: {
        value->vt = VT_R8 | VT_ARRAY;
        SAFEARRAY* array = SafeArrayCreateVector(VT_R8, 0, 4);
        if (array != nullptr) {
            double values[4] = {
                static_cast<double>(node->bounds.left),
                static_cast<double>(node->bounds.top),
                static_cast<double>(node->bounds.right - node->bounds.left),
                static_cast<double>(node->bounds.bottom - node->bounds.top),
            };
            for (LONG index = 0; index < 4; ++index) {
                SafeArrayPutElement(array, &index, &values[index]);
            }
            value->parray = array;
        }
        break;
    }
    case UIA_IsEnabledPropertyId:
        set_bool(*value, node->enabled);
        break;
    case UIA_IsKeyboardFocusablePropertyId:
        set_bool(*value, node->focusable);
        break;
    case UIA_HasKeyboardFocusPropertyId:
        set_bool(*value, host_->is_focused(node->id, node->focused));
        break;
    case UIA_IsControlElementPropertyId:
        set_bool(*value, true);
        break;
    case UIA_IsContentElementPropertyId:
        set_bool(*value, true);
        break;
    case UIA_IsOffscreenPropertyId:
        set_bool(*value, node->offscreen ||
                             !intersects(node->bounds, resolved.tree->bounds));
        break;
    case UIA_IsPasswordPropertyId:
        set_bool(*value, false);
        break;
    case UIA_PositionInSetPropertyId:
        if (node->position_in_set > 0) {
            set_int(*value, node->position_in_set);
        }
        break;
    case UIA_SizeOfSetPropertyId:
        if (node->size_of_set > 0) {
            set_int(*value, node->size_of_set);
        }
        break;
    case UIA_FrameworkIdPropertyId:
        set_string(*value, L"Win32");
        break;
    case UIA_ClassNamePropertyId:
        set_string(*value, is_root() ? L"Unforgettable" : L"");
        break;
    case UIA_IsInvokePatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_InvokePatternId));
        break;
    case UIA_IsSelectionPatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_SelectionPatternId));
        break;
    case UIA_IsSelectionItemPatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_SelectionItemPatternId));
        break;
    case UIA_IsValuePatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_ValuePatternId));
        break;
    case UIA_IsScrollPatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_ScrollPatternId));
        break;
    case UIA_IsScrollItemPatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_ScrollItemPatternId));
        break;
    case UIA_IsTogglePatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_TogglePatternId));
        break;
    case UIA_ToggleToggleStatePropertyId:
        set_int(*value, node->toggled ? ToggleState_On : ToggleState_Off);
        break;
    case UIA_IsGridPatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_GridPatternId));
        break;
    case UIA_IsGridItemPatternAvailablePropertyId:
        set_bool(*value, pattern_is_available(*node, UIA_GridItemPatternId));
        break;
    case UIA_GridRowCountPropertyId:
        set_int(*value, node->grid_row_count);
        break;
    case UIA_GridColumnCountPropertyId:
        set_int(*value, node->grid_column_count);
        break;
    case UIA_GridItemRowPropertyId:
        set_int(*value, node->grid_item_row);
        break;
    case UIA_GridItemColumnPropertyId:
        set_int(*value, node->grid_item_column);
        break;
    case UIA_GridItemRowSpanPropertyId:
        set_int(*value, node->grid_item_row_span);
        break;
    case UIA_GridItemColumnSpanPropertyId:
        set_int(*value, node->grid_item_column_span);
        break;
    case UIA_LiveSettingPropertyId:
        set_int(*value, static_cast<int>(node->live_region ? LiveSetting::Polite
                                                           : LiveSetting::Off));
        break;
    case UIA_ScrollVerticallyScrollablePropertyId:
        set_bool(*value, node->vertically_scrollable);
        break;
    case UIA_ScrollVerticalScrollPercentPropertyId:
        value->vt = VT_R8;
        value->dblVal = node->vertically_scrollable ? node->vertical_scroll_percent
                                                   : UIA_ScrollPatternNoScroll;
        break;
    case UIA_ScrollVerticalViewSizePropertyId:
        value->vt = VT_R8;
        value->dblVal = node->vertically_scrollable ? node->vertical_view_size : 100.0;
        break;
    case UIA_ValueValuePropertyId:
        if (std::optional<std::wstring> text = host_->value_for(id_)) {
            set_string(*value, *text);
        } else {
            set_string(*value, node->value);
        }
        break;
    case UIA_ValueIsReadOnlyPropertyId:
        set_bool(*value, !node->editable);
        break;
    case UIA_SelectionCanSelectMultiplePropertyId:
        set_bool(*value, node->multi_select);
        break;
    case UIA_SelectionIsSelectionRequiredPropertyId:
        set_bool(*value, node->selection_required);
        break;
    case UIA_SelectionItemIsSelectedPropertyId:
        set_bool(*value, host_->is_selected(node->id, node->selected));
        break;
    default:
        break;
    }
    return S_OK;
}

HRESULT Element::Navigate(NavigateDirection direction,
                          IRawElementProviderFragment** provider) {
    if (provider == nullptr) {
        return E_INVALIDARG;
    }
    *provider = nullptr;
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    const AccessibilityNode* node = resolved.node;

    ComPtr<Element> target;
    switch (direction) {
    case NavigateDirection_Parent:
        if (resolved.path.empty()) {
            return S_OK;
        }
        target = child_at(resolved.tree, std::vector<std::size_t>(
                                              resolved.path.begin(), resolved.path.end() - 1));
        break;
    case NavigateDirection_FirstChild:
        if (node->children.empty()) {
            return S_OK;
        }
        target = child_at(resolved.tree, [&] {
            std::vector<std::size_t> child_path = resolved.path;
            child_path.push_back(0);
            return child_path;
        }());
        break;
    case NavigateDirection_LastChild:
        if (node->children.empty()) {
            return S_OK;
        }
        target = child_at(resolved.tree, [&] {
            std::vector<std::size_t> child_path = resolved.path;
            child_path.push_back(node->children.size() - 1);
            return child_path;
        }());
        break;
    case NavigateDirection_NextSibling:
        target = sibling(1);
        break;
    case NavigateDirection_PreviousSibling:
        target = sibling(-1);
        break;
    default:
        return S_OK;
    }
    if (target == nullptr) {
        return S_OK;
    }
    return target.CopyTo(provider);
}

HRESULT Element::GetRuntimeId(SAFEARRAY** runtime_id) {
    if (runtime_id == nullptr) {
        return E_INVALIDARG;
    }
    *runtime_id = SafeArrayCreateVector(VT_I4, 0, 2);
    if (*runtime_id == nullptr) {
        return E_OUTOFMEMORY;
    }
    LONG index = 0;
    int value = UiaAppendRuntimeId;
    SafeArrayPutElement(*runtime_id, &index, &value);
    index = 1;
    value = static_cast<int>(stable_hash(id_));
    SafeArrayPutElement(*runtime_id, &index, &value);
    return S_OK;
}

HRESULT Element::get_BoundingRectangle(UiaRect* rectangle) {
    if (rectangle == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    rectangle->left = static_cast<double>(resolved.node->bounds.left);
    rectangle->top = static_cast<double>(resolved.node->bounds.top);
    rectangle->width =
        static_cast<double>(resolved.node->bounds.right - resolved.node->bounds.left);
    rectangle->height =
        static_cast<double>(resolved.node->bounds.bottom - resolved.node->bounds.top);
    return S_OK;
}

HRESULT Element::GetEmbeddedFragmentRoots(SAFEARRAY** roots) {
    if (roots == nullptr) {
        return E_INVALIDARG;
    }
    *roots = nullptr;
    return S_FALSE;
}

HRESULT Element::SetFocus() {
    return run(AccessibilityAction::Focus);
}

HRESULT Element::get_FragmentRoot(IRawElementProviderFragmentRoot** root) {
    if (root == nullptr) {
        return E_INVALIDARG;
    }
    *root = nullptr;
    Element* provider = host_->root.load();
    if (provider == nullptr) {
        return S_FALSE;
    }
    *root = static_cast<IRawElementProviderFragmentRoot*>(provider);
    (*root)->AddRef();
    return S_OK;
}

HRESULT Element::ElementProviderFromPoint(double x, double y,
                                          IRawElementProviderFragment** provider) {
    if (provider == nullptr) {
        return E_INVALIDARG;
    }
    *provider = nullptr;
    const Tree tree = host_->snapshot();
    if (tree == nullptr) {
        return S_OK;
    }
    std::vector<std::size_t> path;
    std::vector<std::size_t> best;
    int depth = -1;
    find_at_point(*tree, x, y, path, best, depth);
    if (depth < 0) {
        return S_OK;
    }
    const AccessibilityNode* node = descend(*tree, best);
    if (node == nullptr) {
        return S_OK;
    }
    ComPtr<Element> target = make_element(host_, best, node->id);
    return target.CopyTo(provider);
}

HRESULT Element::GetFocus(IRawElementProviderFragment** provider) {
    if (provider == nullptr) {
        return E_INVALIDARG;
    }
    *provider = nullptr;
    std::wstring focused;
    if (host_->focus_override(focused)) {
        if (focused.empty()) {
            return S_OK;
        }
        ComPtr<Element> target = element_for_id(host_, focused);
        if (target != nullptr) {
            return target.CopyTo(provider);
        }
    }
    const Tree tree = host_->snapshot();
    if (tree != nullptr) {
        std::vector<std::size_t> path;
        std::vector<std::size_t> found_path;
        const AccessibilityNode* node = find_focused(*tree, path, found_path);
        if (node != nullptr) {
            ComPtr<Element> target = make_element(host_, found_path, node->id);
            return target.CopyTo(provider);
        }
    }
    if (is_root()) {
        *provider = static_cast<IRawElementProviderFragment*>(this);
        AddRef();
    }
    return S_OK;
}

HRESULT Element::Invoke() {
    return run(AccessibilityAction::Invoke);
}

HRESULT Element::GetSelection(SAFEARRAY** selection) {
    if (selection == nullptr) {
        return E_INVALIDARG;
    }
    *selection = nullptr;
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }

    std::vector<ComPtr<Element>> selected;
    const auto live_selection = host_->selection_for(id_);
    for (std::size_t index = 0; index < resolved.node->children.size(); ++index) {
        const AccessibilityNode& child = resolved.node->children[index];
        const bool is_selected =
            live_selection != nullptr ? live_selection->contains(child.id) : child.selected;
        if (!is_selected) {
            continue;
        }
        std::vector<std::size_t> child_path = resolved.path;
        child_path.push_back(index);
        selected.push_back(make_element(host_, std::move(child_path), child.id));
    }

    SAFEARRAY* array = SafeArrayCreateVector(VT_UNKNOWN, 0, static_cast<ULONG>(selected.size()));
    if (array == nullptr) {
        return E_OUTOFMEMORY;
    }
    for (LONG index = 0; index < static_cast<LONG>(selected.size()); ++index) {
        SafeArrayPutElement(array, &index, selected[static_cast<std::size_t>(index)].Get());
    }
    *selection = array;
    return S_OK;
}

HRESULT Element::get_CanSelectMultiple(BOOL* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    *value = resolved.node != nullptr && resolved.node->multi_select ? TRUE : FALSE;
    return S_OK;
}

HRESULT Element::get_IsSelectionRequired(BOOL* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    *value = resolved.node != nullptr && resolved.node->selection_required ? TRUE : FALSE;
    return S_OK;
}

HRESULT Element::Select() {
    return run(AccessibilityAction::Select);
}

HRESULT Element::AddToSelection() {
    return run(AccessibilityAction::AddToSelection);
}

HRESULT Element::RemoveFromSelection() {
    return run(AccessibilityAction::RemoveFromSelection);
}

HRESULT Element::get_IsSelected(BOOL* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    *value = resolved.node != nullptr && host_->is_selected(id_, resolved.node->selected)
                 ? TRUE
                 : FALSE;
    return S_OK;
}

HRESULT Element::get_SelectionContainer(IRawElementProviderSimple** container) {
    if (container == nullptr) {
        return E_INVALIDARG;
    }
    *container = nullptr;
    if (path_.empty()) {
        return S_OK;
    }
    const Tree tree = host_->snapshot();
    if (tree == nullptr) {
        return S_OK;
    }
    ComPtr<Element> parent =
        child_at(tree, std::vector<std::size_t>(path_.begin(), path_.end() - 1));
    return parent.CopyTo(container);
}

HRESULT Element::SetValue(LPCWSTR value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    return run(AccessibilityAction::SetValue, value);
}

HRESULT Element::get_Value(BSTR* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    *value = nullptr;
    const Resolved resolved = resolve();
    if (resolved.node != nullptr) {
        const std::wstring text = host_->value_for(id_).value_or(resolved.node->value);
        *value = SysAllocString(text.c_str());
    }
    return S_OK;
}

HRESULT Element::get_IsReadOnly(BOOL* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    *value = resolved.node != nullptr && !resolved.node->editable ? TRUE : FALSE;
    return S_OK;
}

HRESULT Element::Scroll(ScrollAmount horizontal_amount, ScrollAmount vertical_amount) {
    if (horizontal_amount != ScrollAmount_NoAmount) {
        return UIA_E_INVALIDOPERATION;
    }
    if (vertical_amount == ScrollAmount_NoAmount) {
        return S_OK;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->vertically_scrollable) {
        return UIA_E_INVALIDOPERATION;
    }
    switch (vertical_amount) {
    case ScrollAmount_SmallIncrement:
        return run(AccessibilityAction::Scroll, L"small-increment");
    case ScrollAmount_SmallDecrement:
        return run(AccessibilityAction::Scroll, L"small-decrement");
    case ScrollAmount_LargeIncrement:
        return run(AccessibilityAction::Scroll, L"large-increment");
    case ScrollAmount_LargeDecrement:
        return run(AccessibilityAction::Scroll, L"large-decrement");
    default:
        return E_INVALIDARG;
    }
}

HRESULT Element::SetScrollPercent(double horizontal_percent, double vertical_percent) {
    if (horizontal_percent != UIA_ScrollPatternNoScroll) {
        return UIA_E_INVALIDOPERATION;
    }
    if (vertical_percent == UIA_ScrollPatternNoScroll) {
        return S_OK;
    }
    if (vertical_percent < 0.0 || vertical_percent > 100.0) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->vertically_scrollable) {
        return UIA_E_INVALIDOPERATION;
    }
    const long hundredths = static_cast<long>(vertical_percent * 100.0 + 0.5);
    return run(AccessibilityAction::SetScrollPercent, std::to_wstring(hundredths));
}

HRESULT Element::get_HorizontallyScrollable(BOOL* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    *value = FALSE;
    return S_OK;
}

HRESULT Element::get_VerticallyScrollable(BOOL* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    *value = resolved.node->vertically_scrollable ? TRUE : FALSE;
    return S_OK;
}

HRESULT Element::get_HorizontalScrollPercent(double* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    *value = UIA_ScrollPatternNoScroll;
    return S_OK;
}

HRESULT Element::get_VerticalScrollPercent(double* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    *value = resolved.node->vertically_scrollable ? resolved.node->vertical_scroll_percent
                                                  : UIA_ScrollPatternNoScroll;
    return S_OK;
}

HRESULT Element::get_HorizontalViewSize(double* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    *value = 100.0;
    return S_OK;
}

HRESULT Element::get_VerticalViewSize(double* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    *value = resolved.node->vertically_scrollable ? resolved.node->vertical_view_size : 100.0;
    return S_OK;
}

HRESULT Element::ScrollIntoView() {
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->scroll_item) {
        return UIA_E_INVALIDOPERATION;
    }
    return run(AccessibilityAction::ScrollIntoView);
}

HRESULT Element::Toggle() {
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->toggleable) {
        return UIA_E_INVALIDOPERATION;
    }
    return run(AccessibilityAction::Toggle);
}

HRESULT Element::get_ToggleState(ToggleState* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->toggleable) {
        return UIA_E_INVALIDOPERATION;
    }
    *value = resolved.node->toggled ? ToggleState_On : ToggleState_Off;
    return S_OK;
}

HRESULT Element::GetItem(int row, int column, IRawElementProviderSimple** item) {
    if (item == nullptr) {
        return E_INVALIDARG;
    }
    *item = nullptr;
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid) {
        return UIA_E_INVALIDOPERATION;
    }
    if (row < 0 || row >= resolved.node->grid_row_count || column < 0 ||
        column >= resolved.node->grid_column_count) {
        return E_INVALIDARG;
    }
    for (std::size_t index = 0; index < resolved.node->children.size(); ++index) {
        const AccessibilityNode& child = resolved.node->children[index];
        if (!child.grid_item || child.grid_item_row != row) {
            continue;
        }
        if (column < child.grid_item_column ||
            column >= child.grid_item_column + child.grid_item_column_span) {
            continue;
        }
        std::vector<std::size_t> child_path = resolved.path;
        child_path.push_back(index);
        ComPtr<Element> element = child_at(resolved.tree, std::move(child_path));
        if (element == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        return element.CopyTo(item);
    }
    return UIA_E_ELEMENTNOTAVAILABLE;
}

HRESULT Element::get_RowCount(int* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid) {
        return UIA_E_INVALIDOPERATION;
    }
    *value = resolved.node->grid_row_count;
    return S_OK;
}

HRESULT Element::get_ColumnCount(int* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid) {
        return UIA_E_INVALIDOPERATION;
    }
    *value = resolved.node->grid_column_count;
    return S_OK;
}

HRESULT Element::get_Row(int* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid_item) {
        return UIA_E_INVALIDOPERATION;
    }
    *value = resolved.node->grid_item_row;
    return S_OK;
}

HRESULT Element::get_Column(int* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid_item) {
        return UIA_E_INVALIDOPERATION;
    }
    *value = resolved.node->grid_item_column;
    return S_OK;
}

HRESULT Element::get_RowSpan(int* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid_item) {
        return UIA_E_INVALIDOPERATION;
    }
    *value = resolved.node->grid_item_row_span;
    return S_OK;
}

HRESULT Element::get_ColumnSpan(int* value) {
    if (value == nullptr) {
        return E_INVALIDARG;
    }
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid_item) {
        return UIA_E_INVALIDOPERATION;
    }
    *value = resolved.node->grid_item_column_span;
    return S_OK;
}

HRESULT Element::get_ContainingGrid(IRawElementProviderSimple** grid) {
    if (grid == nullptr) {
        return E_INVALIDARG;
    }
    *grid = nullptr;
    const Resolved resolved = resolve();
    if (resolved.node == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (!resolved.node->grid_item || resolved.path.empty()) {
        return UIA_E_INVALIDOPERATION;
    }
    std::vector<std::size_t> parent_path(resolved.path.begin(), resolved.path.end() - 1);
    ComPtr<Element> parent = child_at(resolved.tree, std::move(parent_path));
    if (parent == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    return parent.CopyTo(grid);
}

namespace {

class Provider final : public AccessibilityProvider {
public:
    explicit Provider(std::shared_ptr<Host> host) : host_(std::move(host)) {
        host_->rebuild();
        ComPtr<Element> root = make_element(host_, {}, L"root");
        host_->root.store(root.Get());
        root_ = std::move(root);
    }

    ~Provider() override {
        host_->clear_callbacks();
    }

    [[nodiscard]] IRawElementProviderSimple* Root() override {
        host_->refresh_if_dirty();
        return root_.Get();
    }

    void Invalidate() override {
        host_->invalidate();
    }

    void NotifyStructureChanged(std::wstring_view node_id) override {
        host_->invalidate();
        if (UiaClientsAreListening() == FALSE) {
            return;
        }
        ComPtr<Element> element = element_for_id(host_, node_id);
        if (element != nullptr) {
            UiaRaiseStructureChangedEvent(element.Get(), StructureChangeType_ChildrenInvalidated,
                                          nullptr, 0);
        }
    }

    void NotifySelectionChanged(std::wstring_view node_id,
                                std::vector<std::wstring> selected_ids,
                                std::optional<std::wstring> focused_id) override {
        host_->set_selection(std::wstring(node_id), selected_ids);
        if (focused_id) {
            host_->set_focused(*focused_id);
        }
        if (UiaClientsAreListening() == FALSE) {
            return;
        }
        ComPtr<Element> container = element_for_id(host_, node_id);
        if (container != nullptr) {
            UiaRaiseAutomationEvent(container.Get(), UIA_Selection_InvalidatedEventId);
        }
        for (const std::wstring& id : selected_ids) {
            ComPtr<Element> item = element_for_id(host_, id);
            if (item != nullptr) {
                UiaRaiseAutomationEvent(item.Get(), UIA_SelectionItem_ElementSelectedEventId);
            }
        }
        if (focused_id) {
            ComPtr<Element> item = element_for_id(host_, *focused_id);
            if (item != nullptr) {
                UiaRaiseAutomationEvent(item.Get(), UIA_AutomationFocusChangedEventId);
            }
        }
    }

    void NotifyFocusChanged(std::wstring_view node_id) override {
        host_->set_focused(std::wstring(node_id));
        if (UiaClientsAreListening() == FALSE) {
            return;
        }
        ComPtr<Element> element = element_for_id(host_, node_id);
        if (element != nullptr) {
            UiaRaiseAutomationEvent(element.Get(), UIA_AutomationFocusChangedEventId);
        }
    }

    void NotifyNameChanged(std::wstring_view node_id, std::wstring name) override {
        if (!host_->set_name(std::wstring(node_id), name)) {
            return;
        }
        if (UiaClientsAreListening() == FALSE) {
            return;
        }
        ComPtr<Element> element = element_for_id(host_, node_id);
        if (element == nullptr) {
            return;
        }
        VARIANT old_value;
        VariantInit(&old_value);
        VARIANT new_value;
        set_string(new_value, name);
        UiaRaiseAutomationPropertyChangedEvent(element.Get(), UIA_NamePropertyId, old_value,
                                               new_value);
        VariantClear(&new_value);
    }

    void NotifyValueChanged(std::wstring_view node_id, std::wstring value) override {
        if (!host_->set_value(std::wstring(node_id), value)) {
            return;
        }
        if (UiaClientsAreListening() == FALSE) {
            return;
        }
        ComPtr<Element> element = element_for_id(host_, node_id);
        if (element == nullptr) {
            return;
        }
        VARIANT old_value;
        VariantInit(&old_value);
        VARIANT new_value;
        set_string(new_value, value);
        UiaRaiseAutomationPropertyChangedEvent(element.Get(), UIA_ValueValuePropertyId,
                                               old_value, new_value);
        VariantClear(&new_value);
    }

    void NotifyLiveRegionChanged(std::wstring_view node_id) override {
        if (UiaClientsAreListening() == FALSE) {
            return;
        }
        ComPtr<Element> element = element_for_id(host_, node_id);
        if (element != nullptr) {
            UiaRaiseAutomationEvent(element.Get(), UIA_LiveRegionChangedEventId);
        }
    }

private:
    std::shared_ptr<Host> host_;
    ComPtr<Element> root_;
};

} // namespace

std::shared_ptr<AccessibilityProvider> CreateAccessibilityProvider(
    HWND window, std::function<AccessibilityNode()> build_tree,
    std::function<void(const std::wstring&, AccessibilityAction, const std::wstring&)> action) {
    auto host = std::make_shared<Host>();
    host->window.store(window);
    host->ui_thread_id = GetCurrentThreadId();
    host->build = std::move(build_tree);
    host->action = std::move(action);
    return std::make_shared<Provider>(std::move(host));
}

} // namespace uf::platform
