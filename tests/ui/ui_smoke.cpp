// End-to-end smoke test for the window-hosted UI Automation provider.
//
// The test launches the real application on a disposable folder, finds the
// window through the UI Automation client API, checks the exposed tree, selects
// a file, opens a folder, goes back, opens and uses the settings menu, and
// closes the window through its exposed close button. It needs an interactive
// desktop; it is intentionally not part of the core unit suite.

#include <windows.h>

#include <objbase.h>
#include <oleauto.h>
#include <uiautomationclient.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr DWORD kStartTimeoutMs = 30000;
constexpr DWORD kActionTimeoutMs = 15000;

int failures = 0;

void check(bool condition, const char* description) {
    if (condition) {
        return;
    }
    ++failures;
    std::printf("  FAIL  %s\n", description);
}

std::wstring read_string(IUIAutomationElement* element, PROPERTYID property) {
    VARIANT value;
    VariantInit(&value);
    if (element == nullptr || FAILED(element->GetCurrentPropertyValue(property, &value))) {
        return {};
    }
    std::wstring text;
    if (value.vt == VT_BSTR && value.bstrVal != nullptr) {
        text = value.bstrVal;
    }
    VariantClear(&value);
    return text;
}

RECT read_rect(IUIAutomationElement* element) {
    RECT rect{};
    VARIANT value;
    VariantInit(&value);
    if (element == nullptr || FAILED(element->GetCurrentPropertyValue(
                                  UIA_BoundingRectanglePropertyId, &value))) {
        return rect;
    }
    if ((value.vt & VT_ARRAY) != 0 && value.parray != nullptr &&
        value.parray->cDims == 1 && value.parray->rgsabound[0].cElements == 4) {
        double* data = nullptr;
        if (SUCCEEDED(SafeArrayAccessData(value.parray, reinterpret_cast<void**>(&data)))) {
            rect.left = static_cast<LONG>(data[0]);
            rect.top = static_cast<LONG>(data[1]);
            rect.right = static_cast<LONG>(data[0] + data[2]);
            rect.bottom = static_cast<LONG>(data[1] + data[3]);
            SafeArrayUnaccessData(value.parray);
        }
    }
    VariantClear(&value);
    return rect;
}

bool read_bool(IUIAutomationElement* element, PROPERTYID property) {
    VARIANT value;
    VariantInit(&value);
    if (element == nullptr || FAILED(element->GetCurrentPropertyValue(property, &value))) {
        return false;
    }
    const bool result = value.vt == VT_BOOL && value.boolVal != VARIANT_FALSE;
    VariantClear(&value);
    return result;
}

int read_int(IUIAutomationElement* element, PROPERTYID property) {
    VARIANT value;
    VariantInit(&value);
    if (element == nullptr || FAILED(element->GetCurrentPropertyValue(property, &value))) {
        return 0;
    }
    const int result = value.vt == VT_I4 ? value.lVal : 0;
    VariantClear(&value);
    return result;
}

bool same_text(std::wstring_view first, std::wstring_view second) {
    if (first.empty() || second.empty()) {
        return first.empty() && second.empty();
    }
    return CompareStringOrdinal(first.data(), static_cast<int>(first.size()), second.data(),
                                static_cast<int>(second.size()), TRUE) == CSTR_EQUAL;
}

template <typename Predicate>
bool wait_for(Predicate predicate, DWORD timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return predicate();
}

/// Records LiveRegionChanged events so a test can prove that the status line
/// announces action feedback to assistive technology.
class LiveRegionHandler final : public IUIAutomationEventHandler {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IUIAutomationEventHandler) {
            *object = static_cast<IUIAutomationEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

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

    HRESULT STDMETHODCALLTYPE HandleAutomationEvent(IUIAutomationElement* sender,
                                                    EVENTID event_id) override {
        (void)sender;
        if (event_id == UIA_LiveRegionChangedEventId) {
            fired_.store(true, std::memory_order_relaxed);
        }
        return S_OK;
    }

    [[nodiscard]] bool fired() const {
        return fired_.load(std::memory_order_relaxed);
    }

    void reset() {
        fired_.store(false, std::memory_order_relaxed);
    }

private:
    std::atomic<ULONG> references_{1};
    std::atomic<bool> fired_{false};
};

class Process {
public:
    ~Process() {
        if (process_ != nullptr) {
            WaitForSingleObject(process_, 0);
            if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) {
                TerminateProcess(process_, 1);
            }
            CloseHandle(process_);
        }
        if (thread_ != nullptr) {
            CloseHandle(thread_);
        }
    }

    bool launch(const std::wstring& executable, const std::wstring& arguments) {
        std::wstring command = L"\"" + executable + L"\" " + arguments;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION information{};
        if (CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                           CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &startup,
                           &information) == FALSE) {
            std::printf("  CreateProcess failed: %lu\n", GetLastError());
            return false;
        }
        process_ = information.hProcess;
        thread_ = information.hThread;
        id_ = information.dwProcessId;
        return true;
    }

    [[nodiscard]] DWORD id() const noexcept {
        return id_;
    }

    [[nodiscard]] bool exited() {
        return process_ != nullptr && WaitForSingleObject(process_, 0) == WAIT_OBJECT_0;
    }

    [[nodiscard]] bool wait_for_exit(DWORD timeout_ms) {
        return process_ != nullptr && WaitForSingleObject(process_, timeout_ms) == WAIT_OBJECT_0;
    }

    [[nodiscard]] DWORD exit_code() const {
        DWORD code = 1;
        return process_ != nullptr && GetExitCodeProcess(process_, &code) != FALSE ? code : 1;
    }

private:
    HANDLE process_ = nullptr;
    HANDLE thread_ = nullptr;
    DWORD id_ = 0;
};

/// Like wait_for, but stops as soon as the application exits so the test never
/// sends UI Automation requests to a dead provider.
template <typename Predicate>
bool wait_for_app(Predicate predicate, DWORD timeout_ms, Process& process) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (process.exited()) {
            return false;
        }
        if (predicate()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return !process.exited() && predicate();
}

struct ProcessDialogSearch {
    DWORD process_id = 0;
    HWND dialog = nullptr;
};

BOOL CALLBACK find_process_dialog_proc(HWND window, LPARAM parameter) {
    auto* search = reinterpret_cast<ProcessDialogSearch*>(parameter);
    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    if (process_id != search->process_id || IsWindowVisible(window) == FALSE) {
        return TRUE;
    }
    wchar_t class_name[64]{};
    if (GetClassNameW(window, class_name, static_cast<int>(std::size(class_name))) > 0 &&
        wcscmp(class_name, L"#32770") == 0) {
        search->dialog = window;
        return FALSE;
    }
    return TRUE;
}

/// Finds a visible Win32 dialog owned by the application. Shell property
/// sheets run their own modal loop, so this avoids UI Automation while the app
/// thread is busy.
HWND find_process_dialog(DWORD process_id) {
    ProcessDialogSearch search;
    search.process_id = process_id;
    EnumWindows(find_process_dialog_proc, reinterpret_cast<LPARAM>(&search));
    return search.dialog;
}

ComPtr<IUIAutomationElement> find_window(IUIAutomation* automation, DWORD process_id) {
    ComPtr<IUIAutomationElement> root;
    if (FAILED(automation->GetRootElement(&root)) || root == nullptr) {
        return nullptr;
    }
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_I4;
    value.lVal = static_cast<LONG>(process_id);
    ComPtr<IUIAutomationCondition> condition;
    if (FAILED(automation->CreatePropertyCondition(UIA_ProcessIdPropertyId, value, &condition))) {
        return nullptr;
    }
    ComPtr<IUIAutomationElement> window;
    if (FAILED(root->FindFirst(TreeScope_Children, condition.Get(), &window))) {
        return nullptr;
    }
    return window;
}

ComPtr<IUIAutomationElement> find_by_id(IUIAutomation* automation, IUIAutomationElement* root,
                                        const wchar_t* id, TreeScope scope = TreeScope_Descendants) {
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(id);
    if (value.bstrVal == nullptr) {
        return nullptr;
    }
    ComPtr<IUIAutomationCondition> condition;
    const HRESULT created =
        automation->CreatePropertyCondition(UIA_AutomationIdPropertyId, value, &condition);
    VariantClear(&value);
    if (FAILED(created)) {
        return nullptr;
    }
    ComPtr<IUIAutomationElement> element;
    if (FAILED(root->FindFirst(scope, condition.Get(), &element))) {
        return nullptr;
    }
    return element;
}

ComPtr<IUIAutomationElement> find_by_control_type(IUIAutomation* automation,
                                                  IUIAutomationElement* root,
                                                  CONTROLTYPEID type, TreeScope scope) {
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_I4;
    value.lVal = static_cast<LONG>(type);
    ComPtr<IUIAutomationCondition> condition;
    const HRESULT created =
        automation->CreatePropertyCondition(UIA_ControlTypePropertyId, value, &condition);
    if (FAILED(created)) {
        return nullptr;
    }
    ComPtr<IUIAutomationElement> element;
    if (FAILED(root->FindFirst(scope, condition.Get(), &element))) {
        return nullptr;
    }
    return element;
}

std::vector<ComPtr<IUIAutomationElement>> children(IUIAutomation* automation,
                                                   IUIAutomationElement* root) {
    std::vector<ComPtr<IUIAutomationElement>> result;
    ComPtr<IUIAutomationCondition> condition;
    if (FAILED(automation->CreateTrueCondition(&condition))) {
        return result;
    }
    ComPtr<IUIAutomationElementArray> array;
    if (FAILED(root->FindAll(TreeScope_Children, condition.Get(), &array)) || array == nullptr) {
        return result;
    }
    int length = 0;
    if (FAILED(array->get_Length(&length))) {
        return result;
    }
    result.reserve(static_cast<std::size_t>(length));
    for (int index = 0; index < length; ++index) {
        ComPtr<IUIAutomationElement> element;
        if (SUCCEEDED(array->GetElement(index, &element)) && element != nullptr) {
            result.push_back(std::move(element));
        }
    }
    return result;
}

bool contains_name(const std::vector<ComPtr<IUIAutomationElement>>& elements,
                   std::wstring_view name) {
    for (const ComPtr<IUIAutomationElement>& element : elements) {
        if (same_text(read_string(element.Get(), UIA_NamePropertyId), name)) {
            return true;
        }
    }
    return false;
}

bool invoke(IUIAutomationElement* element) {
    ComPtr<IUnknown> unknown;
    ComPtr<IUIAutomationInvokePattern> pattern;
    if (element == nullptr) {
        std::printf("  invoke: no element\n");
        return false;
    }
    HRESULT result = element->GetCurrentPattern(UIA_InvokePatternId, &unknown);
    if (FAILED(result) || unknown == nullptr || FAILED(unknown.As(&pattern)) ||
        pattern == nullptr) {
        std::printf("  invoke: no pattern (0x%08lX)\n", static_cast<unsigned long>(result));
        return false;
    }
    result = pattern->Invoke();
    if (FAILED(result)) {
        std::printf("  invoke: call failed (0x%08lX)\n", static_cast<unsigned long>(result));
        return false;
    }
    return true;
}

bool set_value(IUIAutomationElement* element, const std::wstring& value) {
    ComPtr<IUnknown> unknown;
    ComPtr<IUIAutomationValuePattern> pattern;
    if (element == nullptr ||
        FAILED(element->GetCurrentPattern(UIA_ValuePatternId, &unknown)) ||
        unknown == nullptr || FAILED(unknown.As(&pattern)) || pattern == nullptr) {
        return false;
    }
    BSTR text = SysAllocString(value.c_str());
    if (text == nullptr) {
        return false;
    }
    const HRESULT result = pattern->SetValue(text);
    SysFreeString(text);
    return SUCCEEDED(result);
}

bool select(IUIAutomationElement* element) {
    ComPtr<IUnknown> unknown;
    ComPtr<IUIAutomationSelectionItemPattern> pattern;
    if (element == nullptr ||
        FAILED(element->GetCurrentPattern(UIA_SelectionItemPatternId, &unknown)) ||
        unknown == nullptr || FAILED(unknown.As(&pattern)) || pattern == nullptr) {
        return false;
    }
    return SUCCEEDED(pattern->Select());
}

bool add_to_selection(IUIAutomationElement* element) {
    ComPtr<IUnknown> unknown;
    ComPtr<IUIAutomationSelectionItemPattern> pattern;
    if (element == nullptr ||
        FAILED(element->GetCurrentPattern(UIA_SelectionItemPatternId, &unknown)) ||
        unknown == nullptr || FAILED(unknown.As(&pattern)) || pattern == nullptr) {
        return false;
    }
    return SUCCEEDED(pattern->AddToSelection());
}

bool selected(IUIAutomationElement* element) {
    return read_bool(element, UIA_SelectionItemIsSelectedPropertyId);
}

bool keyboard_focused(IUIAutomationElement* element) {
    return read_bool(element, UIA_HasKeyboardFocusPropertyId);
}

// Synthetic Alt chords must keep the modifier down while the posted system-key
// message is dispatched through TranslateMessage. Releasing it too early makes
// the window see a plain key, and a letter chord can also become a WM_CHAR.
void press_alt_key(HWND window, UINT key) {
    keybd_event(VK_MENU, 0, 0, 0);
    Sleep(60);
    PostMessageW(window, WM_SYSKEYDOWN, key, 0);
    PostMessageW(window, WM_SYSKEYUP, key, 0);
    Sleep(80);
    keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
}

// A posted key is read with GetKeyState when the window dispatches it, so the
// modifier must stay down until after the posted message has been handled.
void press_ctrl_key(HWND window, UINT key) {
    keybd_event(VK_CONTROL, 0, 0, 0);
    Sleep(60);
    PostMessageW(window, WM_KEYDOWN, key, 0);
    PostMessageW(window, WM_KEYUP, key, 0);
    Sleep(80);
    keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0);
}

bool any_child_focused(IUIAutomation* automation, IUIAutomationElement* element) {
    if (element == nullptr) {
        return false;
    }
    for (const ComPtr<IUIAutomationElement>& child : children(automation, element)) {
        if (keyboard_focused(child.Get())) {
            return true;
        }
    }
    return false;
}

bool interactive_desktop() {
    USEROBJECTFLAGS flags{};
    DWORD needed = 0;
    if (GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof(flags),
                                  &needed) == FALSE) {
        return false;
    }
    return (flags.dwFlags & WSF_VISIBLE) != 0;
}

std::wstring temp_folder_path() {
    std::error_code code;
    const std::filesystem::path base = std::filesystem::temp_directory_path(code);
    if (code) {
        return {};
    }
    return (base / (L"unforgettable-ui-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                    std::to_wstring(GetTickCount64())))
        .wstring();
}

void append_u16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
}

void append_u32(std::string& out, std::uint32_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 24) & 0xFF));
}

std::uint32_t zip_crc32(std::string_view data) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const unsigned char byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

/// Writes a small standard ZIP with stored entries, so Quick Look can walk a
/// real archive during the fixture setup.
void write_stored_zip(const std::filesystem::path& path,
                      const std::vector<std::pair<std::string, std::string>>& entries) {
    struct CentralRecord {
        std::uint32_t offset = 0;
        std::uint32_t crc = 0;
        std::uint32_t size = 0;
        std::string name;
    };

    std::string out;
    std::vector<CentralRecord> central;
    for (const auto& [name, data] : entries) {
        CentralRecord record{ static_cast<std::uint32_t>(out.size()), zip_crc32(data),
                              static_cast<std::uint32_t>(data.size()), name };
        append_u32(out, 0x04034b50);
        append_u16(out, 20);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, record.crc);
        append_u32(out, record.size);
        append_u32(out, record.size);
        append_u16(out, static_cast<std::uint16_t>(name.size()));
        append_u16(out, 0);
        out += name;
        out += data;
        central.push_back(std::move(record));
    }

    const std::uint32_t central_offset = static_cast<std::uint32_t>(out.size());
    for (const CentralRecord& record : central) {
        append_u32(out, 0x02014b50);
        append_u16(out, 20);
        append_u16(out, 20);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, record.crc);
        append_u32(out, record.size);
        append_u32(out, record.size);
        append_u16(out, static_cast<std::uint16_t>(record.name.size()));
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, 0);
        append_u32(out, record.offset);
        out += record.name;
    }
    const std::uint32_t central_size =
        static_cast<std::uint32_t>(out.size()) - central_offset;
    append_u32(out, 0x06054b50);
    append_u16(out, 0);
    append_u16(out, 0);
    append_u16(out, static_cast<std::uint16_t>(central.size()));
    append_u16(out, static_cast<std::uint16_t>(central.size()));
    append_u32(out, central_size);
    append_u32(out, central_offset);
    append_u16(out, 0);

    std::ofstream file(path, std::ios::binary);
    file.write(out.data(), static_cast<std::streamsize>(out.size()));
}

bool create_fixture(const std::wstring& folder, std::wstring& error) {
    std::error_code code;
    std::filesystem::create_directories(folder, code);
    if (code) {
        error = L"could not create the fixture folder";
        return false;
    }
    const std::filesystem::path root(folder);
    std::filesystem::create_directories(root / L"Folder", code);
    if (code) {
        error = L"could not create the fixture subfolder";
        return false;
    }
    std::filesystem::create_directories(root / L"Folder" / L"Level one" / L"Level two", code);
    if (code) {
        error = L"could not create the fixture deep folder";
        return false;
    }
    {
        std::ofstream file(root / L"alpha.txt", std::ios::binary);
        file << "alpha\n";
    }
    {
        std::ofstream file(root / L"beta.txt", std::ios::binary);
        file << "beta\n";
    }
    // A real ZIP fixture lets Quick Look summarize archive contents.
    write_stored_zip(root / L"fixture.zip",
                     { { "note.txt", "Archive preview fixture.\n" } });
    // A preview longer than the card exercises the draggable text scrollbar.
    {
        std::ofstream file(root / L"long.txt", std::ios::binary);
        for (int line = 1; line <= 80; ++line) {
            file << "Long preview line " << line << " of the fixture.\n";
        }
    }
    {
        std::ofstream file(root / L"Folder" / L"inside.txt", std::ios::binary);
        file << "inside\n";
    }
    // A unique word on a known line lets the content-search test check that
    // Quick Look reveals the matching line.
    {
        std::ofstream file(root / L"Folder" / L"notes.txt", std::ios::binary);
        for (int line = 1; line <= 20; ++line) {
            if (line == 12) {
                file << "The underground station opens at dawn.\n";
            } else {
                file << "Filler line " << line << ".\n";
            }
        }
    }
    // A tiny real bitmap lets the Quick Look zoom test send a wheel event and
    // read the resulting magnification through UI Automation.
    {
        constexpr int kImageWidth = 8;
        constexpr int kImageHeight = 8;
        constexpr int kRowBytes = ((kImageWidth * 3 + 3) / 4) * 4;
        constexpr std::uint32_t kPixelBytes =
            static_cast<std::uint32_t>(kRowBytes * kImageHeight);
        unsigned char header[54]{};
        header[0] = 'B';
        header[1] = 'M';
        const std::uint32_t file_size = 54U + kPixelBytes;
        std::memcpy(header + 2, &file_size, 4);
        const std::uint32_t pixel_offset = 54U;
        std::memcpy(header + 10, &pixel_offset, 4);
        const std::uint32_t info_size = 40U;
        std::memcpy(header + 14, &info_size, 4);
        const std::int32_t bitmap_width = kImageWidth;
        std::memcpy(header + 18, &bitmap_width, 4);
        const std::int32_t bitmap_height = kImageHeight;
        std::memcpy(header + 22, &bitmap_height, 4);
        const std::uint16_t planes = 1;
        std::memcpy(header + 26, &planes, 2);
        const std::uint16_t bits_per_pixel = 24;
        std::memcpy(header + 28, &bits_per_pixel, 2);
        std::memcpy(header + 34, &kPixelBytes, 4);
        std::vector<unsigned char> pixels(kPixelBytes, 0);
        for (int y = 0; y < kImageHeight; ++y) {
            for (int x = 0; x < kImageWidth; ++x) {
                const std::size_t index =
                    static_cast<std::size_t>(y * kRowBytes + x * 3);
                pixels[index] = static_cast<unsigned char>(0x30 + x * 0x10);
                pixels[index + 1] = static_cast<unsigned char>(0x60 + y * 0x10);
                pixels[index + 2] = 0xC0;
            }
        }
        std::ofstream file(root / L"pixel.bmp", std::ios::binary);
        file.write(reinterpret_cast<const char*>(header), 54);
        file.write(reinterpret_cast<const char*>(pixels.data()),
                   static_cast<std::streamsize>(pixels.size()));
    }
    // Enough rows to exercise the UI Automation ScrollPattern.
    std::filesystem::create_directories(root / L"Folder" / L"Many", code);
    if (code) {
        error = L"could not create the scroll fixture folder";
        return false;
    }
    for (int index = 1; index <= 40; ++index) {
        wchar_t name[32]{};
        swprintf_s(name, L"row%02d.txt", index);
        std::ofstream file(root / L"Folder" / L"Many" / name, std::ios::binary);
        file << "row\n";
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("Unforgettable UI automation smoke test\n\n");

    const std::wstring executable =
        argc > 1 ? std::filesystem::path(argv[1]).wstring() : std::wstring();
    if (executable.empty() || GetFileAttributesW(executable.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::printf("The Unforgettable executable was not found.\n");
        return 1;
    }

    // UI Automation needs a visible window station. Continuous integration
    // agents often run in a non-interactive session, so skip instead of failing.
    if (!interactive_desktop()) {
        std::printf("No interactive desktop is available; skipping the UI smoke test.\n");
        return 0;
    }

    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) {
        std::printf("COM could not be initialized: 0x%08lX\n", static_cast<unsigned long>(com));
        return 1;
    }
    const bool uninitialize = SUCCEEDED(com);

    const std::wstring folder = temp_folder_path();
    std::wstring fixture_error;
    if (folder.empty() || !create_fixture(folder, fixture_error)) {
        std::printf("Fixture setup failed: %ls\n", fixture_error.c_str());
        if (uninitialize) {
            CoUninitialize();
        }
        return 1;
    }

    ComPtr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&automation))) ||
        automation == nullptr) {
        std::printf("The UI Automation client could not be created.\n");
        std::filesystem::remove_all(folder);
        if (uninitialize) {
            CoUninitialize();
        }
        return 1;
    }

    Process process;
    if (!process.launch(executable, L"--child \"" + folder + L"\"")) {
        std::filesystem::remove_all(folder);
        if (uninitialize) {
            CoUninitialize();
        }
        return 1;
    }

    ComPtr<IUIAutomationElement> window;
    const bool appeared = wait_for(
        [&] {
            if (process.exited()) {
                return true;
            }
            window = find_window(automation.Get(), process.id());
            return window != nullptr;
        },
        kStartTimeoutMs);
    std::printf("[ %s ] window appears\n", appeared && window != nullptr ? "PASS" : "FAIL");
    check(appeared && window != nullptr, "the application window is visible to UI Automation");
    if (window == nullptr) {
        (void)process.wait_for_exit(1000);
        std::filesystem::remove_all(folder);
        if (uninitialize) {
            CoUninitialize();
        }
        return 1;
    }

    // UI Automation actions do not activate the window. Put it in front so a
    // background window cannot deactivate it and dismiss a menu mid-test.
    UIA_HWND native_window = nullptr;
    if (SUCCEEDED(window->get_CurrentNativeWindowHandle(&native_window)) &&
        native_window != nullptr) {
        SetForegroundWindow(reinterpret_cast<HWND>(native_window));
        SetFocus(reinterpret_cast<HWND>(native_window));
    }

    const std::wstring title = read_string(window.Get(), UIA_NamePropertyId);
    std::printf("  title: %ls\n", title.c_str());
    check(title.find(L"Unforgettable") != std::wstring::npos, "the window title is exposed");
    const RECT window_rect = read_rect(window.Get());
    check(window_rect.right > window_rect.left && window_rect.bottom > window_rect.top,
          "the window has real screen bounds");

    ComPtr<IUIAutomationElement> list = find_by_id(automation.Get(), window.Get(),
                                                   L"pane.primary.list");
    std::printf("[ %s ] file list is exposed\n", list != nullptr ? "PASS" : "FAIL");
    check(list != nullptr, "the primary file list is in the tree");
    if (list != nullptr) {
        check(same_text(read_string(list.Get(), UIA_NamePropertyId), folder),
              "the file list is showing the requested folder");
        const RECT list_rect = read_rect(list.Get());
        check(list_rect.right > list_rect.left && list_rect.bottom > list_rect.top,
              "the file list has real screen bounds");

        std::vector<ComPtr<IUIAutomationElement>> rows;
        const bool rows_appeared = wait_for_app(
            [&] {
                rows = children(automation.Get(), list.Get());
                return contains_name(rows, L"alpha.txt") &&
                       contains_name(rows, L"beta.txt") && contains_name(rows, L"Folder");
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] rows are exposed\n", rows_appeared ? "PASS" : "FAIL");
        check(contains_name(rows, L"alpha.txt"), "alpha.txt is exposed as a row");
        check(contains_name(rows, L"beta.txt"), "beta.txt is exposed as a row");
        check(contains_name(rows, L"Folder"), "Folder is exposed as a row");

        {
            ComPtr<IUIAutomationElement> columns =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.columns");
            const std::vector<ComPtr<IUIAutomationElement>> column_buttons =
                columns != nullptr ? children(automation.Get(), columns.Get())
                                   : std::vector<ComPtr<IUIAutomationElement>>{};
            bool columns_ready = column_buttons.size() >= 2;
            bool has_name = false;
            bool positions_ready = !column_buttons.empty();
            int expected_position = 1;
            for (const ComPtr<IUIAutomationElement>& button : column_buttons) {
                const std::wstring name = read_string(button.Get(), UIA_NamePropertyId);
                has_name = has_name || name == L"Name" || name == L"Nombre";
                columns_ready = columns_ready && !name.empty() &&
                                read_bool(button.Get(), UIA_IsEnabledPropertyId);
                positions_ready =
                    positions_ready &&
                    read_int(button.Get(), UIA_PositionInSetPropertyId) ==
                        expected_position &&
                    read_int(button.Get(), UIA_SizeOfSetPropertyId) ==
                        static_cast<int>(column_buttons.size());
                ++expected_position;
            }
            std::printf("[ %s ] visible column headers expose sort buttons\n",
                        columns_ready && has_name ? "PASS" : "FAIL");
            check(columns_ready && has_name,
                  "the Name column and the other visible headers are accessible buttons");
            check(positions_ready,
                  "visible column headers report their position in the set");
        }

        // The active sort is published as item status, so a screen reader can
        // tell which column orders the folder and in which direction.
        {
            ComPtr<IUIAutomationElement> columns =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.columns");
            int sort_headers = 0;
            bool header_status_valid = true;
            for (const ComPtr<IUIAutomationElement>& header :
                 columns != nullptr ? children(automation.Get(), columns.Get())
                                    : std::vector<ComPtr<IUIAutomationElement>>{}) {
                const std::wstring status =
                    read_string(header.Get(), UIA_ItemStatusPropertyId);
                if (status.empty()) {
                    continue;
                }
                ++sort_headers;
                header_status_valid =
                    header_status_valid &&
                    (status.find(L"ascend") != std::wstring::npos ||
                     status.find(L"descend") != std::wstring::npos);
            }
            std::printf("[ %s ] the sorted column reports its direction\n",
                        sort_headers == 1 && header_status_valid ? "PASS" : "FAIL");
            check(sort_headers == 1,
                  "exactly one column header reports the active sort");
            check(header_status_valid,
                  "the active column reports ascending or descending");

            const std::wstring list_status =
                read_string(list.Get(), UIA_ItemStatusPropertyId);
            check(!list_status.empty(),
                  "the file list reports the folder sort order");
        }

        // The file list is a data grid: clients can read its row and visible
        // column counts and locate the item that fills a position.
        {
            ComPtr<IUnknown> grid_unknown;
            ComPtr<IUIAutomationGridPattern> grid_pattern;
            const bool grid_exposed =
                SUCCEEDED(list->GetCurrentPattern(UIA_GridPatternId, &grid_unknown)) &&
                grid_unknown != nullptr && SUCCEEDED(grid_unknown.As(&grid_pattern)) &&
                grid_pattern != nullptr;
            std::printf("[ %s ] the file list publishes a grid\n",
                        grid_exposed ? "PASS" : "FAIL");
            check(grid_exposed, "the file list exposes GridPattern");

            int grid_rows = -1;
            int grid_columns = -1;
            if (grid_exposed) {
                grid_pattern->get_CurrentRowCount(&grid_rows);
                grid_pattern->get_CurrentColumnCount(&grid_columns);
            }
            const std::size_t exposed_rows = children(automation.Get(), list.Get()).size();
            check(grid_rows == static_cast<int>(exposed_rows),
                  "the grid row count matches the exposed items");
            check(grid_columns >= 1, "the grid reports at least the name column");

            ComPtr<IUIAutomationElement> first_cell;
            ComPtr<IUnknown> item_unknown;
            ComPtr<IUIAutomationGridItemPattern> item_pattern;
            const bool item_exposed =
                grid_exposed &&
                SUCCEEDED(grid_pattern->GetItem(0, 0, &first_cell)) &&
                first_cell != nullptr &&
                SUCCEEDED(first_cell->GetCurrentPattern(UIA_GridItemPatternId,
                                                        &item_unknown)) &&
                item_unknown != nullptr && SUCCEEDED(item_unknown.As(&item_pattern)) &&
                item_pattern != nullptr;
            std::printf("[ %s ] grid items report their position\n",
                        item_exposed ? "PASS" : "FAIL");
            check(item_exposed, "the first grid item publishes GridItemPattern");
            if (item_exposed) {
                int item_row = -1;
                int item_column = -1;
                int item_row_span = -1;
                int item_column_span = -1;
                ComPtr<IUIAutomationElement> containing_grid;
                item_pattern->get_CurrentRow(&item_row);
                item_pattern->get_CurrentColumn(&item_column);
                item_pattern->get_CurrentRowSpan(&item_row_span);
                item_pattern->get_CurrentColumnSpan(&item_column_span);
                item_pattern->get_CurrentContainingGrid(&containing_grid);
                check(item_row == 0 && item_column == 0 && item_row_span == 1,
                      "the first item sits at the top row");
                check(item_column_span == grid_columns,
                      "a row spans every visible column");
                check(containing_grid != nullptr &&
                          same_text(read_string(containing_grid.Get(),
                                                UIA_AutomationIdPropertyId),
                                    L"pane.primary.list"),
                      "the item reports its containing grid");
            }

            ComPtr<IUIAutomationElement> status =
                find_by_id(automation.Get(), window.Get(), L"status");
            check(status != nullptr &&
                      !read_bool(status.Get(), UIA_IsGridPatternAvailablePropertyId),
                  "only the file list publishes the grid pattern");
        }

        // Quick Look decodes a real text preview on its worker thread and
        // publishes both the summary and the decoded text to UI Automation.
        if (native_window != nullptr) {
            const HWND app_window = reinterpret_cast<HWND>(native_window);
            ComPtr<IUIAutomationElement> alpha;
            for (const ComPtr<IUIAutomationElement>& row : rows) {
                if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"alpha.txt")) {
                    alpha = row;
                    break;
                }
            }
            check(select(alpha.Get()), "alpha.txt accepts a selection for Quick Look");
            PostMessageW(app_window, WM_KEYDOWN, VK_SPACE, 0);
            PostMessageW(app_window, WM_KEYUP, VK_SPACE, 0);
            const bool preview_opened = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> preview =
                        find_by_id(automation.Get(), current.Get(), L"quicklook");
                    return preview != nullptr &&
                           same_text(read_string(preview.Get(), UIA_NamePropertyId),
                                     L"alpha.txt") &&
                           !read_string(preview.Get(), UIA_HelpTextPropertyId).empty() &&
                           find_by_id(automation.Get(), preview.Get(), L"quicklook.text") !=
                               nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] Quick Look exposes the file summary and its text\n",
                        preview_opened ? "PASS" : "FAIL");
            check(preview_opened,
                  "Quick Look publishes the subtitle and the decoded text preview");

            // The arrow keys move through the list and the preview follows
            // the selection instead of dismissing the card.
            if (preview_opened) {
                const auto preview_title = [&]() -> std::wstring {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return {};
                    }
                    ComPtr<IUIAutomationElement> preview =
                        find_by_id(automation.Get(), current.Get(), L"quicklook");
                    return preview != nullptr
                               ? read_string(preview.Get(), UIA_NamePropertyId)
                               : std::wstring();
                };
                PostMessageW(app_window, WM_KEYDOWN, VK_DOWN, 0);
                PostMessageW(app_window, WM_KEYUP, VK_DOWN, 0);
                const bool preview_followed = wait_for_app(
                    [&] {
                        const std::wstring title = preview_title();
                        return !title.empty() && !same_text(title, L"alpha.txt");
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] Down previews the next item\n",
                            preview_followed ? "PASS" : "FAIL");
                check(preview_followed,
                      "Down moves the selection and Quick Look follows it");
                PostMessageW(app_window, WM_KEYDOWN, VK_UP, 0);
                PostMessageW(app_window, WM_KEYUP, VK_UP, 0);
                const bool preview_returned = wait_for_app(
                    [&] { return same_text(preview_title(), L"alpha.txt"); },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] Up returns the preview to the previous item\n",
                            preview_returned ? "PASS" : "FAIL");
                check(preview_returned,
                      "Up moves the selection back and Quick Look follows it");
            }

            // A command that does not belong to the preview dismisses it before
            // acting, so Refresh never leaves a stale card over the new list.
            PostMessageW(app_window, WM_KEYDOWN, VK_F5, 0);
            PostMessageW(app_window, WM_KEYUP, VK_F5, 0);
            const bool command_closed_preview = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(), L"quicklook") == nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] a background command dismisses Quick Look\n",
                        command_closed_preview ? "PASS" : "FAIL");
            check(command_closed_preview,
                  "a shortcut outside the preview closes it before acting");
            PostMessageW(app_window, WM_KEYDOWN, VK_SPACE, 0);
            PostMessageW(app_window, WM_KEYUP, VK_SPACE, 0);
            wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(), L"quicklook") != nullptr;
                },
                kActionTimeoutMs, process);
            PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
            PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
            const bool preview_closed = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(), L"quicklook") == nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] Escape closes Quick Look\n",
                        preview_closed ? "PASS" : "FAIL");
            check(preview_closed, "the preview overlay leaves the tree after Escape");

            // Alt combinations go through the system-key path. Alt+D must
            // dismiss the card before the address editor takes focus instead of
            // leaving the preview under an active editor.
            PostMessageW(app_window, WM_KEYDOWN, VK_SPACE, 0);
            PostMessageW(app_window, WM_KEYUP, VK_SPACE, 0);
            const bool preview_reopened = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(), L"quicklook") != nullptr;
                },
                kActionTimeoutMs, process);
            check(preview_reopened, "Quick Look reopens for the Alt shortcut check");
            if (preview_reopened) {
                press_alt_key(app_window, 'D');
                const bool alt_edit_closed_preview = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr ||
                            find_by_id(automation.Get(), current.Get(), L"quicklook") !=
                                nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> path =
                            find_by_id(automation.Get(), current.Get(), L"toolbar.path");
                        return path != nullptr && keyboard_focused(path.Get());
                    },
                    kActionTimeoutMs, process);
                std::printf(
                    "[ %s ] an Alt command dismisses Quick Look before it acts\n",
                    alt_edit_closed_preview ? "PASS" : "FAIL");
                check(alt_edit_closed_preview,
                      "Alt+D closes the preview and focuses the address editor");
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> path =
                            find_by_id(automation.Get(), current.Get(), L"toolbar.path");
                        return path != nullptr && !keyboard_focused(path.Get());
                    },
                    kActionTimeoutMs, process);
            }

            // Back is a navigation command even while the address editor is
            // open. It must cancel the edit, otherwise the old folder's text
            // stays focused over the listing that already moved back.
            {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                ComPtr<IUIAutomationElement> folder_entry;
                if (current != nullptr) {
                    for (const ComPtr<IUIAutomationElement>& row :
                         children(automation.Get(), list.Get())) {
                        if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                      L"Folder")) {
                            folder_entry = row;
                            break;
                        }
                    }
                }
                check(select(folder_entry.Get()), "Folder accepts a selection for the back check");
                PostMessageW(app_window, WM_KEYDOWN, VK_RETURN, 0);
                PostMessageW(app_window, WM_KEYUP, VK_RETURN, 0);
                const std::wstring folder_path = folder + L"\\Folder";
                const bool folder_opened = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> list_now =
                            window_now != nullptr
                                ? find_by_id(automation.Get(), window_now.Get(),
                                             L"pane.primary.list")
                                : nullptr;
                        return list_now != nullptr &&
                               same_text(read_string(list_now.Get(), UIA_NamePropertyId),
                                         folder_path);
                    },
                    kActionTimeoutMs, process);
                check(folder_opened, "Folder opens for the address editor check");
                if (folder_opened) {
                    press_ctrl_key(app_window, 'L');
                    const bool editor_opened = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            ComPtr<IUIAutomationElement> path =
                                window_now != nullptr
                                    ? find_by_id(automation.Get(), window_now.Get(),
                                                 L"toolbar.path")
                                    : nullptr;
                            return path != nullptr && keyboard_focused(path.Get());
                        },
                        kActionTimeoutMs, process);
                    check(editor_opened, "Ctrl+L focuses the address editor");
                    if (editor_opened) {
                        press_alt_key(app_window, VK_LEFT);
                        const bool back_cancelled_editor = wait_for_app(
                            [&] {
                                ComPtr<IUIAutomationElement> window_now =
                                    find_window(automation.Get(), process.id());
                                if (window_now == nullptr) {
                                    return false;
                                }
                                ComPtr<IUIAutomationElement> list_now =
                                    find_by_id(automation.Get(), window_now.Get(),
                                               L"pane.primary.list");
                                ComPtr<IUIAutomationElement> path =
                                    find_by_id(automation.Get(), window_now.Get(),
                                               L"toolbar.path");
                                return list_now != nullptr &&
                                       same_text(read_string(list_now.Get(),
                                                             UIA_NamePropertyId),
                                                 folder) &&
                                       path != nullptr && !keyboard_focused(path.Get());
                            },
                            kActionTimeoutMs, process);
                        std::printf(
                            "[ %s ] Alt+Left cancels the address editor before navigating\n",
                            back_cancelled_editor ? "PASS" : "FAIL");
                        check(back_cancelled_editor,
                              "the address editor closes and the list goes back");
                    }
                }
            }

            // A system-key command commits a pending rename instead of silently
            // discarding the name when the command changes the folder.
            {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                ComPtr<IUIAutomationElement> list_now =
                    current != nullptr
                        ? find_by_id(automation.Get(), current.Get(), L"pane.primary.list")
                        : nullptr;
                ComPtr<IUIAutomationElement> alpha_row;
                if (list_now != nullptr) {
                    for (const ComPtr<IUIAutomationElement>& row :
                         children(automation.Get(), list_now.Get())) {
                        if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                      L"alpha.txt")) {
                            alpha_row = row;
                            break;
                        }
                    }
                }
                check(select(alpha_row.Get()), "alpha.txt accepts a selection for the Alt rename check");
                PostMessageW(app_window, WM_KEYDOWN, VK_F2, 0);
                PostMessageW(app_window, WM_KEYUP, VK_F2, 0);
                ComPtr<IUIAutomationElement> rename_editor;
                const bool editor_ready = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        rename_editor =
                            window_now != nullptr
                                ? find_by_id(automation.Get(), window_now.Get(),
                                             L"rename.editor")
                                : nullptr;
                        return rename_editor != nullptr;
                    },
                    kActionTimeoutMs, process);
                check(editor_ready, "F2 opens the rename editor for the Alt check");
                if (editor_ready) {
                    check(set_value(rename_editor.Get(), L"alt-committed.txt"),
                          "the rename editor accepts the Alt check name");
                    press_alt_key(app_window, VK_RIGHT);
                    const bool committed = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            if (window_now == nullptr) {
                                return false;
                            }
                            ComPtr<IUIAutomationElement> list_again =
                                find_by_id(automation.Get(), window_now.Get(),
                                           L"pane.primary.list");
                            ComPtr<IUIAutomationElement> editor =
                                find_by_id(automation.Get(), window_now.Get(),
                                           L"rename.editor");
                            return editor == nullptr && list_again != nullptr &&
                                   same_text(read_string(list_again.Get(),
                                                         UIA_NamePropertyId),
                                             folder + L"\\Folder") &&
                                   std::filesystem::exists(
                                       std::filesystem::path(folder) /
                                       L"alt-committed.txt");
                        },
                        kActionTimeoutMs, process);
                    std::printf("[ %s ] an Alt navigation commits a pending rename\n",
                                committed ? "PASS" : "FAIL");
                    check(committed,
                          "Alt+Right renames the file before it navigates");
                    press_alt_key(app_window, VK_LEFT);
                    wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            ComPtr<IUIAutomationElement> list_again =
                                window_now != nullptr
                                    ? find_by_id(automation.Get(), window_now.Get(),
                                                 L"pane.primary.list")
                                    : nullptr;
                            return list_again != nullptr &&
                                   same_text(read_string(list_again.Get(),
                                                         UIA_NamePropertyId),
                                             folder);
                        },
                        kActionTimeoutMs, process);
                    std::error_code restore_error;
                    std::filesystem::rename(std::filesystem::path(folder) /
                                                L"alt-committed.txt",
                                            std::filesystem::path(folder) / L"alpha.txt",
                                            restore_error);
                    wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            ComPtr<IUIAutomationElement> list_again =
                                window_now != nullptr
                                    ? find_by_id(automation.Get(), window_now.Get(),
                                                 L"pane.primary.list")
                                    : nullptr;
                            if (list_again == nullptr) {
                                return false;
                            }
                            for (const ComPtr<IUIAutomationElement>& row :
                                 children(automation.Get(), list_again.Get())) {
                                if (same_text(read_string(row.Get(),
                                                          UIA_NamePropertyId),
                                              L"alpha.txt")) {
                                    return true;
                                }
                            }
                            return false;
                        },
                        kActionTimeoutMs, process);
                }
            }

            // A long text preview draws a scroll thumb that can be dragged with
            // the mouse, and UI Automation reports the resulting position.
            {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                ComPtr<IUIAutomationElement> rows_list =
                    current != nullptr
                        ? find_by_id(automation.Get(), current.Get(), L"pane.primary.list")
                        : nullptr;
                ComPtr<IUIAutomationElement> long_row;
                if (rows_list != nullptr) {
                    for (const ComPtr<IUIAutomationElement>& row :
                         children(automation.Get(), rows_list.Get())) {
                        if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                      L"long.txt")) {
                            long_row = row;
                            break;
                        }
                    }
                }
                const bool long_selected = long_row != nullptr && select(long_row.Get());
                check(long_selected,
                      "long.txt accepts a selection for its scrollable preview");
                if (long_selected) {
                    PostMessageW(app_window, WM_KEYDOWN, VK_SPACE, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_SPACE, 0);
                    RECT preview_rect{};
                    const bool scroll_preview_opened = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            ComPtr<IUIAutomationElement> preview =
                                window_now != nullptr
                                    ? find_by_id(automation.Get(), window_now.Get(),
                                                 L"quicklook")
                                    : nullptr;
                            if (preview == nullptr ||
                                !same_text(read_string(preview.Get(),
                                                       UIA_NamePropertyId),
                                           L"long.txt")) {
                                return false;
                            }
                            preview_rect = read_rect(preview.Get());
                            return preview_rect.right > preview_rect.left &&
                                   preview_rect.bottom > preview_rect.top;
                        },
                        kActionTimeoutMs, process);
                    std::printf("[ %s ] the long text preview opens\n",
                                scroll_preview_opened ? "PASS" : "FAIL");
                    check(scroll_preview_opened,
                          "the long text publishes a preview to scroll");

                    auto preview_help = [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> preview =
                            window_now != nullptr
                                ? find_by_id(automation.Get(), window_now.Get(),
                                             L"quicklook")
                                : nullptr;
                        return preview != nullptr
                                   ? read_string(preview.Get(), UIA_HelpTextPropertyId)
                                   : std::wstring();
                    };
                    const auto reports_scroll = [](const std::wstring& help,
                                                   int percent) {
                        const std::wstring number = std::to_wstring(percent) + L"%";
                        return help.find(std::wstring(L"Scrolled ") + number) !=
                                   std::wstring::npos ||
                               help.find(std::wstring(L"Desplazado ") + number) !=
                                   std::wstring::npos;
                    };

                    PostMessageW(app_window, WM_KEYDOWN, VK_END, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_END, 0);
                    const bool end_reached = wait_for_app(
                        [&] { return reports_scroll(preview_help(), 100); },
                        kActionTimeoutMs, process);
                    std::printf("[ %s ] the End key reaches the preview bottom\n",
                                end_reached ? "PASS" : "FAIL");
                    check(end_reached, "the preview reports its scroll position");

                    PostMessageW(app_window, WM_KEYDOWN, VK_HOME, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_HOME, 0);
                    const bool home_reached = wait_for_app(
                        [&] {
                            const std::wstring help = preview_help();
                            return !reports_scroll(help, 100) &&
                                   help.find(L"Scrolled ") == std::wstring::npos &&
                                   help.find(L"Desplazado ") == std::wstring::npos;
                        },
                        kActionTimeoutMs, process);
                    std::printf("[ %s ] the Home key returns to the preview top\n",
                                home_reached ? "PASS" : "FAIL");
                    check(home_reached, "the unscrolled preview hides the position");

                    // At the top the thumb starts at the track top, so the
                    // grab point is always inside it whatever its height.
                    const UINT window_dpi = GetDpiForWindow(app_window);
                    const float scale =
                        static_cast<float>(window_dpi == 0 ? 96 : window_dpi) / 96.0f;
                    const int track_x =
                        preview_rect.right - static_cast<int>(36.0f * scale);
                    const int track_top =
                        preview_rect.top + static_cast<int>(104.0f * scale);
                    const int track_bottom =
                        preview_rect.bottom - static_cast<int>(70.0f * scale);
                    POINT grab{ track_x, track_top + static_cast<int>(12.0f * scale) };
                    POINT release{ track_x,
                                   track_bottom - static_cast<int>(4.0f * scale) };
                    ScreenToClient(app_window, &grab);
                    ScreenToClient(app_window, &release);
                    PostMessageW(app_window, WM_MOUSEMOVE, 0,
                                 MAKELPARAM(grab.x, grab.y));
                    PostMessageW(app_window, WM_LBUTTONDOWN, MK_LBUTTON,
                                 MAKELPARAM(grab.x, grab.y));
                    const int travel = release.y - grab.y;
                    for (int step = 1; step <= 6; ++step) {
                        POINT point{ grab.x, grab.y + travel * step / 6 };
                        PostMessageW(app_window, WM_MOUSEMOVE, MK_LBUTTON,
                                     MAKELPARAM(point.x, point.y));
                    }
                    PostMessageW(app_window, WM_LBUTTONUP, 0,
                                 MAKELPARAM(release.x, release.y));
                    const bool dragged = wait_for_app(
                        [&] { return reports_scroll(preview_help(), 100); },
                        kActionTimeoutMs, process);
                    std::printf("[ %s ] dragging the scrollbar reaches the bottom\n",
                                dragged ? "PASS" : "FAIL");
                    check(dragged,
                          "the preview scrollbar follows the mouse to the end");

                    PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                    wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            return window_now != nullptr &&
                                   find_by_id(automation.Get(), window_now.Get(),
                                              L"quicklook") == nullptr;
                        },
                        kActionTimeoutMs, process);
                }
            }

            // A folder preview reports its recursive size and contents from
            // the worker thread, so a folder is no longer an empty card.
            ComPtr<IUIAutomationElement> folder_row;
            for (const ComPtr<IUIAutomationElement>& row : rows) {
                if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"Folder")) {
                    folder_row = row;
                    break;
                }
            }
            check(select(folder_row.Get()), "Folder accepts a selection for its preview");

            // The folder menu now offers Quick Look, because the preview can
            // report the folder's recursive contents.
            bool folder_menu_has_quick_look = false;
            if (folder_row != nullptr) {
                const RECT folder_rect = read_rect(folder_row.Get());
                POINT folder_point{ (folder_rect.left + folder_rect.right) / 2,
                                    (folder_rect.top + folder_rect.bottom) / 2 };
                ScreenToClient(app_window, &folder_point);
                const LPARAM folder_position =
                    MAKELPARAM(folder_point.x, folder_point.y);
                PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, folder_position);
                PostMessageW(app_window, WM_RBUTTONUP, 0, folder_position);
                folder_menu_has_quick_look = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> menu =
                            current != nullptr
                                ? find_by_id(automation.Get(), current.Get(), L"menu")
                                : nullptr;
                        if (menu == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& item :
                             children(automation.Get(), menu.Get())) {
                            const std::wstring name =
                                read_string(item.Get(), UIA_NamePropertyId);
                            if (name == L"Quick Look" || name == L"Vista r\u00E1pida") {
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        return current != nullptr &&
                               find_by_id(automation.Get(), current.Get(), L"menu") == nullptr;
                    },
                    kActionTimeoutMs, process);
            }
            std::printf("[ %s ] the folder menu offers Quick Look\n",
                        folder_menu_has_quick_look ? "PASS" : "FAIL");
            check(folder_menu_has_quick_look,
                  "the folder context menu exposes Quick Look");

            PostMessageW(app_window, WM_KEYDOWN, VK_SPACE, 0);
            PostMessageW(app_window, WM_KEYUP, VK_SPACE, 0);
            const bool folder_summary = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> preview =
                        find_by_id(automation.Get(), current.Get(), L"quicklook");
                    if (preview == nullptr ||
                        !same_text(read_string(preview.Get(), UIA_NamePropertyId), L"Folder")) {
                        return false;
                    }
                    const std::wstring help =
                        read_string(preview.Get(), UIA_HelpTextPropertyId);
                    const bool files = help.find(L"42 files") != std::wstring::npos ||
                                       help.find(L"42 archivos") != std::wstring::npos;
                    const bool folders = help.find(L"3 folders") != std::wstring::npos ||
                                         help.find(L"3 carpetas") != std::wstring::npos;
                    return files && folders;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] a folder preview reports its recursive size\n",
                        folder_summary ? "PASS" : "FAIL");
            check(folder_summary,
                  "the folder preview publishes its file and folder counts");

            // The preview offers a real Open action, both as a button and
            // through UI Automation, so a preview is not a dead end.
            ComPtr<IUIAutomationElement> open_button =
                find_by_id(automation.Get(), window.Get(), L"quicklook.open");
            const std::wstring open_name =
                open_button != nullptr ? read_string(open_button.Get(), UIA_NamePropertyId)
                                       : std::wstring();
            const bool open_named =
                open_name == L"Open" || open_name == L"Abrir";
            std::printf("[ %s ] the folder preview offers Open\n",
                        open_button != nullptr && open_named ? "PASS" : "FAIL");
            check(open_button != nullptr && open_named,
                  "Quick Look publishes an Open button for the previewed entry");
            const bool open_requested =
                open_button != nullptr && invoke(open_button.Get());
            const bool opened_from_preview =
                open_requested &&
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_by_id(automation.Get(), window.Get(),
                                       L"pane.primary.list");
                        return current != nullptr &&
                               same_text(read_string(current.Get(), UIA_NamePropertyId),
                                         folder + L"\\Folder");
                    },
                    kActionTimeoutMs, process);
            std::printf("[ %s ] Open activates the previewed folder\n",
                        opened_from_preview ? "PASS" : "FAIL");
            check(opened_from_preview,
                  "invoking Open in Quick Look opens the previewed entry");

            // Return to the fixture root so the later navigation steps still
            // start where they expect.
            ComPtr<IUIAutomationElement> back_from_preview =
                find_by_id(automation.Get(), window.Get(), L"toolbar.back");
            if (opened_from_preview && back_from_preview != nullptr &&
                invoke(back_from_preview.Get())) {
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_by_id(automation.Get(), window.Get(),
                                       L"pane.primary.list");
                        return current != nullptr &&
                               same_text(read_string(current.Get(), UIA_NamePropertyId),
                                         folder);
                    },
                    kActionTimeoutMs, process);
            }
            PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
            PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
            wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(), L"quicklook") == nullptr;
                },
                kActionTimeoutMs, process);
        }

        {
            std::ofstream watched(std::filesystem::path(folder) / L"gamma.txt",
                                  std::ios::binary);
            watched << "gamma\n";
        }
        const bool watch_refreshed = wait_for_app(
            [&] {
                rows = children(automation.Get(), list.Get());
                return contains_name(rows, L"gamma.txt");
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] an external change appears without a manual refresh\n",
                    watch_refreshed ? "PASS" : "FAIL");
        check(watch_refreshed, "a file created outside the app appears in the list");

        ComPtr<IUIAutomationElement> beta;
        for (const ComPtr<IUIAutomationElement>& row : rows) {
            if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"beta.txt")) {
                beta = row;
                break;
            }
        }
        check(select(beta.Get()), "beta.txt accepts a selection request");
        const bool beta_selected =
            wait_for_app([&] { return selected(beta.Get()); }, kActionTimeoutMs, process);
        std::printf("[ %s ] selection through UI Automation\n", beta_selected ? "PASS" : "FAIL");
        check(beta_selected, "beta.txt reports itself as selected");

        ComPtr<IUnknown> selection_unknown;
        ComPtr<IUIAutomationSelectionPattern> selection_pattern;
        if (SUCCEEDED(list->GetCurrentPattern(UIA_SelectionPatternId, &selection_unknown)) &&
            SUCCEEDED(selection_unknown.As(&selection_pattern))) {
            ComPtr<IUIAutomationElementArray> selection;
            int selected_count = -1;
            if (SUCCEEDED(selection_pattern->GetCurrentSelection(&selection)) &&
                selection != nullptr) {
                selection->get_Length(&selected_count);
            }
            std::printf("[ %s ] selection provider answers\n",
                        selected_count == 1 ? "PASS" : "FAIL");
            check(selected_count == 1, "the list reports the selected file");
        } else {
            check(false, "the list exposes the selection pattern");
        }

        // A multiple selection exposes one merged Windows properties sheet.
        ComPtr<IUIAutomationElement> first_file;
        for (const ComPtr<IUIAutomationElement>& row : rows) {
            if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"alpha.txt")) {
                first_file = row;
                break;
            }
        }
        if (native_window != nullptr && first_file != nullptr && beta != nullptr) {
            check(add_to_selection(first_file.Get()),
                  "alpha.txt accepts an add-to-selection request");
            const bool both_selected = wait_for_app(
                [&] { return selected(first_file.Get()) && selected(beta.Get()); },
                kActionTimeoutMs, process);
            if (!both_selected) {
                std::printf("  alpha selected: %d, beta selected: %d\n",
                            selected(first_file.Get()) ? 1 : 0,
                            selected(beta.Get()) ? 1 : 0);
            }
            std::printf("[ %s ] extending the selection keeps both rows selected\n",
                        both_selected ? "PASS" : "FAIL");
            check(both_selected, "both files report themselves as selected");
            if (both_selected) {
                const HWND app_window = reinterpret_cast<HWND>(native_window);
                PostMessageW(app_window, WM_KEYDOWN, VK_SPACE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_SPACE, 0);
                const bool multi_summary = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> preview =
                            current != nullptr
                                ? find_by_id(automation.Get(), current.Get(), L"quicklook")
                                : nullptr;
                        if (preview == nullptr) {
                            return false;
                        }
                        const std::wstring help =
                            read_string(preview.Get(), UIA_HelpTextPropertyId);
                        return help.find(L"Total size") != std::wstring::npos ||
                               help.find(L"Tamaño total") != std::wstring::npos;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] a multi-selection reports its total size\n",
                            multi_summary ? "PASS" : "FAIL");
                check(multi_summary,
                      "the selection summary publishes its byte total");
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        return current != nullptr &&
                               find_by_id(automation.Get(), current.Get(), L"quicklook") ==
                                   nullptr;
                    },
                    kActionTimeoutMs, process);
            }
            if (both_selected) {
                const HWND app_window = reinterpret_cast<HWND>(native_window);
                PostMessageW(app_window, WM_KEYDOWN, VK_APPS, 0);
                PostMessageW(app_window, WM_KEYUP, VK_APPS, 0);
                ComPtr<IUIAutomationElement> multi_menu;
                const bool multi_menu_opened = wait_for_app(
                    [&] {
                        multi_menu = find_by_id(automation.Get(), window.Get(), L"menu");
                        return multi_menu != nullptr;
                    },
                    kActionTimeoutMs, process);
                check(multi_menu_opened, "the multiple selection context menu opens");
                if (multi_menu_opened) {
                    ComPtr<IUIAutomationElement> properties_item;
                    for (const ComPtr<IUIAutomationElement>& item :
                         children(automation.Get(), multi_menu.Get())) {
                        const std::wstring name =
                            read_string(item.Get(), UIA_NamePropertyId);
                        if (name.starts_with(L"Properties") ||
                            name.starts_with(L"Propiedades")) {
                            properties_item = item;
                            break;
                        }
                    }
                    check(properties_item != nullptr,
                          "the multiple selection menu offers Properties");
                    if (properties_item == nullptr) {
                        std::printf("  menu items:");
                        for (const ComPtr<IUIAutomationElement>& item :
                             children(automation.Get(), multi_menu.Get())) {
                            std::printf(" [%ls]",
                                        read_string(item.Get(), UIA_NamePropertyId).c_str());
                        }
                        std::printf("\n");
                    }
                    const bool invoked = invoke(properties_item.Get());
                    check(invoked, "the multiple selection Properties item accepts invoke");
                    HWND properties_dialog = nullptr;
                    const bool dialog_opened =
                        invoked && wait_for_app(
                                       [&] {
                                           properties_dialog =
                                               find_process_dialog(process.id());
                                           return properties_dialog != nullptr;
                                       },
                                       kActionTimeoutMs, process);
                    std::printf(
                        "[ %s ] Properties for several files opens a shell sheet\n",
                        dialog_opened ? "PASS" : "FAIL");
                    check(dialog_opened,
                          "the merged properties sheet opens for a multiple selection");
                    if (dialog_opened) {
                        PostMessageW(properties_dialog, WM_CLOSE, 0, 0);
                        const bool dialog_closed = wait_for_app(
                            [&] { return find_process_dialog(process.id()) == nullptr; },
                            kActionTimeoutMs, process);
                        check(dialog_closed,
                              "closing the merged properties sheet returns control");
                    } else {
                        PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                        PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                    }
                }
            }
            // A selection that mixes files and folders must not present the
            // files-only byte total as the size of everything selected.
            ComPtr<IUIAutomationElement> folder_for_status;
            for (const ComPtr<IUIAutomationElement>& row : rows) {
                if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"Folder")) {
                    folder_for_status = row;
                    break;
                }
            }
            if (folder_for_status != nullptr) {
                check(add_to_selection(folder_for_status.Get()),
                      "Folder joins the current selection");
                const bool status_qualified = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> status =
                            find_by_id(automation.Get(), window.Get(), L"status");
                        const std::wstring text =
                            status != nullptr
                                ? read_string(status.Get(), UIA_NamePropertyId)
                                : std::wstring();
                        return text.find(L"Files only") != std::wstring::npos ||
                               text.find(L"Solo archivos") != std::wstring::npos;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] a mixed selection labels its file-only total\n",
                            status_qualified ? "PASS" : "FAIL");
                check(status_qualified,
                      "the status line says when selected bytes exclude folder contents");
            }
            check(select(beta.Get()),
                  "beta.txt accepts a selection request after Properties");
            wait_for_app([&] { return selected(beta.Get()); }, kActionTimeoutMs, process);
        }

        ComPtr<IUIAutomationElement> folder_item;
        for (const ComPtr<IUIAutomationElement>& row : rows) {
            if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"Folder")) {
                folder_item = row;
                break;
            }
        }
        check(select(folder_item.Get()), "Folder accepts a selection request");
        const bool selection_moved = wait_for_app(
            [&] { return selected(folder_item.Get()) && !selected(beta.Get()); },
            kActionTimeoutMs, process);
        std::printf("[ %s ] selecting another row replaces the selection\n",
                    selection_moved ? "PASS" : "FAIL");
        check(selection_moved, "the previous row stops reporting itself as selected");

        if (native_window != nullptr) {
            const HWND app_window = reinterpret_cast<HWND>(native_window);
            PostMessageW(app_window, WM_KEYDOWN, VK_APPS, 0);
            PostMessageW(app_window, WM_KEYUP, VK_APPS, 0);
            ComPtr<IUIAutomationElement> row_menu;
            const bool menu_opened = wait_for_app(
                [&] {
                    row_menu = find_by_id(automation.Get(), window.Get(), L"menu");
                    return row_menu != nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] the Menu key opens the context menu\n",
                        menu_opened ? "PASS" : "FAIL");
            check(menu_opened, "the Menu key opens the context menu for the focused row");
            if (menu_opened) {
                const std::vector<ComPtr<IUIAutomationElement>> row_items =
                    children(automation.Get(), row_menu.Get());
                const auto row_has = [&](std::wstring_view english,
                                         std::wstring_view spanish) {
                    for (const ComPtr<IUIAutomationElement>& item : row_items) {
                        const std::wstring name =
                            read_string(item.Get(), UIA_NamePropertyId);
                        if ((name == english || name == spanish) &&
                            read_bool(item.Get(), UIA_IsEnabledPropertyId)) {
                            return true;
                        }
                    }
                    return false;
                };
                const bool folder_actions =
                    row_has(L"Open in new tab", L"Abrir en una pesta\u00F1a nueva") &&
                    row_has(L"Open in split view", L"Abrir en vista dividida") &&
                    row_has(L"Open in new window", L"Abrir en una ventana nueva") &&
                    row_has(L"Open in Terminal", L"Abrir en el Terminal");
                std::printf("[ %s ] the folder menu offers window and terminal actions\n",
                            folder_actions ? "PASS" : "FAIL");
                check(folder_actions,
                      "a folder row exposes open in window and Terminal");
                const bool transfer_actions =
                    row_has(L"Copy to\u2026", L"Copiar en\u2026") &&
                    row_has(L"Move to\u2026", L"Mover a\u2026");
                std::printf("[ %s ] the folder menu offers copy and move destinations\n",
                            transfer_actions ? "PASS" : "FAIL");
                check(transfer_actions,
                      "a folder row exposes Copy to and Move to");
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                const bool menu_closed = wait_for_app(
                    [&] {
                        return find_by_id(automation.Get(), window.Get(), L"menu") == nullptr;
                    },
                    kActionTimeoutMs, process);
                check(menu_closed, "Escape closes the context menu");
            }
        }
    }

    ComPtr<IUIAutomationElement> folder_row;
    if (list != nullptr) {
        for (const ComPtr<IUIAutomationElement>& row :
             children(automation.Get(), list.Get())) {
            if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"Folder")) {
                folder_row = row;
                break;
            }
        }
    }
    check(invoke(folder_row.Get()), "the Folder row accepts an invoke request");
    const bool opened = wait_for_app(
        [&] {
            ComPtr<IUIAutomationElement> current =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
            if (current == nullptr) {
                return false;
            }
            return same_text(read_string(current.Get(), UIA_NamePropertyId),
                             folder + L"\\Folder");
        },
        kActionTimeoutMs, process);
    std::printf("[ %s ] activating a folder navigates\n", opened ? "PASS" : "FAIL");
    check(opened, "invoking Folder changes the file list to the subfolder");

    // Right-clicking Back shows the folders already visited and jumps to one.
    ComPtr<IUIAutomationElement> back_button =
        find_by_id(automation.Get(), window.Get(), L"toolbar.back");
    if (native_window != nullptr && back_button != nullptr) {
        const HWND app_window = reinterpret_cast<HWND>(native_window);
        const RECT bounds = read_rect(back_button.Get());
        POINT point{ (bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2 };
        ScreenToClient(app_window, &point);
        const LPARAM position = MAKELPARAM(point.x, point.y);
        PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, position);
        PostMessageW(app_window, WM_RBUTTONUP, 0, position);
        ComPtr<IUIAutomationElement> history_menu;
        const bool history_opened = wait_for_app(
            [&] {
                history_menu = find_by_id(automation.Get(), window.Get(), L"menu");
                return history_menu != nullptr;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] right-clicking Back opens the back history\n",
                    history_opened ? "PASS" : "FAIL");
        check(history_opened, "right-clicking Back opens its history menu");
        if (history_opened) {
            ComPtr<IUIAutomationElement> previous;
            for (const ComPtr<IUIAutomationElement>& item :
                 children(automation.Get(), history_menu.Get())) {
                if (same_text(read_string(item.Get(), UIA_NamePropertyId), folder)) {
                    previous = item;
                    break;
                }
            }
            check(previous != nullptr,
                  "the back history lists the folder that was left");
            const bool jumped = previous != nullptr && invoke(previous.Get());
            const bool restored = jumped && wait_for_app(
                                               [&] {
                                                   ComPtr<IUIAutomationElement> current =
                                                       find_by_id(automation.Get(), window.Get(),
                                                                  L"pane.primary.list");
                                                   return current != nullptr &&
                                                          same_text(read_string(
                                                                        current.Get(),
                                                                        UIA_NamePropertyId),
                                                                    folder);
                                               },
                                               kActionTimeoutMs, process);
            std::printf("[ %s ] a back history entry navigates to that folder\n",
                        restored ? "PASS" : "FAIL");
            check(restored, "choosing a back history entry navigates straight to it");
        }
    }

    ComPtr<IUIAutomationElement> forward_button =
        find_by_id(automation.Get(), window.Get(), L"toolbar.forward");
    check(invoke(forward_button.Get()), "the forward button accepts an invoke request");
    const bool forwarded = wait_for_app(
        [&] {
            ComPtr<IUIAutomationElement> current =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
            return current != nullptr &&
                   same_text(read_string(current.Get(), UIA_NamePropertyId),
                             folder + L"\\Folder");
        },
        kActionTimeoutMs, process);
    std::printf("[ %s ] the forward button returns to the subfolder\n",
                forwarded ? "PASS" : "FAIL");
    check(forwarded, "invoking forward restores the folder that was left");

    ComPtr<IUIAutomationElement> back =
        find_by_id(automation.Get(), window.Get(), L"toolbar.back");
    check(invoke(back.Get()), "the back button accepts an invoke request");
    const bool returned = wait_for_app(
        [&] {
            ComPtr<IUIAutomationElement> current =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
            return current != nullptr &&
                   same_text(read_string(current.Get(), UIA_NamePropertyId), folder);
        },
        kActionTimeoutMs, process);
    std::printf("[ %s ] the back button returns to the folder\n", returned ? "PASS" : "FAIL");
    check(returned, "invoking back restores the previous folder");

    // The file list publishes the ScrollPattern. Opening a folder with more
    // rows than fit and asking for a page scroll must move it.
    const std::wstring many_folder = folder + L"\\Folder\\Many";
    ComPtr<IUIAutomationElement> address =
        find_by_id(automation.Get(), window.Get(), L"toolbar.path");
    check(set_value(address.Get(), many_folder),
          "the address field accepts the scroll fixture folder");
    const bool many_opened = wait_for_app(
        [&] {
            ComPtr<IUIAutomationElement> current =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
            return current != nullptr &&
                   same_text(read_string(current.Get(), UIA_NamePropertyId), many_folder);
        },
        kActionTimeoutMs, process);
    std::printf("[ %s ] a folder with many rows opens\n", many_opened ? "PASS" : "FAIL");
    check(many_opened, "the scroll fixture folder is listed");

    ComPtr<IUIAutomationElement> scroll_list =
        find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
    ComPtr<IUnknown> scroll_unknown;
    ComPtr<IUIAutomationScrollPattern> scroll_pattern;
    const bool scroll_available =
        scroll_list != nullptr &&
        SUCCEEDED(scroll_list->GetCurrentPattern(UIA_ScrollPatternId, &scroll_unknown)) &&
        scroll_unknown != nullptr && SUCCEEDED(scroll_unknown.As(&scroll_pattern)) &&
        scroll_pattern != nullptr;
    std::printf("[ %s ] the file list exposes the ScrollPattern\n",
                scroll_available ? "PASS" : "FAIL");
    check(scroll_available, "the list publishes the scroll provider");
    if (scroll_available) {
        BOOL vertical = FALSE;
        const bool scrollable =
            SUCCEEDED(scroll_pattern->get_CurrentVerticallyScrollable(&vertical)) &&
            vertical != FALSE;
        check(scrollable, "a long listing reports vertical scrolling");
        double before = -1.0;
        check(SUCCEEDED(scroll_pattern->get_CurrentVerticalScrollPercent(&before)) &&
                  before >= 0.0 && before < 1.0,
              "the listing starts at the top");
        check(SUCCEEDED(scroll_pattern->Scroll(ScrollAmount_NoAmount,
                                               ScrollAmount_LargeIncrement)),
              "the ScrollPattern accepts a page increment");
        const bool paged = wait_for_app(
            [&] {
                double percent = 0.0;
                return SUCCEEDED(scroll_pattern->get_CurrentVerticalScrollPercent(&percent)) &&
                       percent > 0.0;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] a ScrollPattern page increment moves the list\n",
                    paged ? "PASS" : "FAIL");
        check(paged, "the list scroll percent grows after a page increment");

        check(SUCCEEDED(scroll_pattern->SetScrollPercent(UIA_ScrollPatternNoScroll, 100.0)),
              "the ScrollPattern accepts a scroll percentage");
        const bool bottom = wait_for_app(
            [&] {
                double percent = 0.0;
                return SUCCEEDED(scroll_pattern->get_CurrentVerticalScrollPercent(&percent)) &&
                       percent >= 99.5;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] setting the scroll percentage reaches the bottom\n",
                    bottom ? "PASS" : "FAIL");
        check(bottom, "a 100 percent request scrolls to the last row");

        // A row in the same folder can bring itself into view through the
        // ScrollItemPattern without the client scrolling the list blindly.
        ComPtr<IUIAutomationElement> first_row;
        for (const ComPtr<IUIAutomationElement>& row :
             children(automation.Get(), scroll_list.Get())) {
            if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"row01.txt")) {
                first_row = row;
                break;
            }
        }
        ComPtr<IUnknown> item_unknown;
        ComPtr<IUIAutomationScrollItemPattern> item_pattern;
        const bool item_available =
            first_row != nullptr &&
            SUCCEEDED(first_row->GetCurrentPattern(UIA_ScrollItemPatternId,
                                                   &item_unknown)) &&
            item_unknown != nullptr && SUCCEEDED(item_unknown.As(&item_pattern)) &&
            item_pattern != nullptr;
        std::printf("[ %s ] a row exposes the ScrollItemPattern\n",
                    item_available ? "PASS" : "FAIL");
        check(item_available, "the row publishes the scroll item provider");
        if (item_available) {
            check(SUCCEEDED(item_pattern->ScrollIntoView()),
                  "ScrollIntoView accepts a request");
            const bool item_scrolled = wait_for_app(
                [&] {
                    double percent = 100.0;
                    return SUCCEEDED(
                               scroll_pattern->get_CurrentVerticalScrollPercent(&percent)) &&
                           percent < 1.0;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] ScrollIntoView returns to the first row\n",
                        item_scrolled ? "PASS" : "FAIL");
            check(item_scrolled, "the scroll percentage returns to the top");
        }
    }

    address = find_by_id(automation.Get(), window.Get(), L"toolbar.path");
    check(set_value(address.Get(), folder),
          "the address field returns to the fixture root");
    const bool root_restored = wait_for_app(
        [&] {
            ComPtr<IUIAutomationElement> current =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
            return current != nullptr &&
                   same_text(read_string(current.Get(), UIA_NamePropertyId), folder);
        },
        kActionTimeoutMs, process);
    check(root_restored, "the fixture root is listed again after scrolling");

    // Typing a partial path in the address editor asks the background worker
    // for matching child folders and publishes them as invokable UIA items.
    {
        ComPtr<IUIAutomationElement> path_element =
            find_by_id(automation.Get(), window.Get(), L"toolbar.path");
        check(path_element != nullptr, "the address field is available for completion");
        if (path_element != nullptr) {
            const HWND app_window = reinterpret_cast<HWND>(native_window);
            check(SUCCEEDED(path_element->SetFocus()),
                  "the address field accepts a focus request for typing");

            const std::wstring prefix = folder + L"\\Fo";
            for (const wchar_t character : prefix) {
                PostMessageW(app_window, WM_CHAR, static_cast<WPARAM>(character), 0);
            }
            ComPtr<IUIAutomationElement> suggestion;
            const bool suggested = wait_for_app(
                [&] {
                    suggestion = find_by_id(automation.Get(), window.Get(),
                                            L"toolbar.suggestion.0");
                    return suggestion != nullptr &&
                           same_text(read_string(suggestion.Get(), UIA_NamePropertyId),
                                     L"Folder");
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] typing a path prefix offers a matching folder\n",
                        suggested ? "PASS" : "FAIL");
            check(suggested, "the address editor publishes path suggestions");
            if (suggested) {
                ComPtr<IUIAutomationElement> suggestion_list =
                    find_by_id(automation.Get(), window.Get(), L"toolbar.suggestions");
                check(suggestion_list != nullptr,
                      "path suggestions are grouped in an accessible list");
                check(suggestion_list != nullptr &&
                          read_int(suggestion_list.Get(), UIA_ControlTypePropertyId) ==
                              UIA_ListControlTypeId,
                      "the suggestion group is exposed as a list");
                check(read_bool(suggestion.Get(),
                                UIA_IsSelectionItemPatternAvailablePropertyId),
                      "a path suggestion publishes its selection state");

                check(select(suggestion.Get()),
                      "a path suggestion accepts a select request");
                const bool pattern_selected = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_by_id(automation.Get(), window.Get(),
                                       L"toolbar.suggestion.0");
                        return current != nullptr &&
                               read_bool(current.Get(),
                                         UIA_SelectionItemIsSelectedPropertyId);
                    },
                    kActionTimeoutMs, process);
                check(pattern_selected,
                      "Select highlights a suggestion without activating it");
                ComPtr<IUIAutomationElement> still_listed =
                    find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
                check(still_listed != nullptr &&
                          same_text(read_string(still_listed.Get(), UIA_NamePropertyId),
                                    folder),
                      "Selecting a suggestion does not navigate");

                PostMessageW(app_window, WM_KEYDOWN, VK_DOWN, 0);
                PostMessageW(app_window, WM_KEYUP, VK_DOWN, 0);
                const bool keyboard_selected = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_by_id(automation.Get(), window.Get(),
                                       L"toolbar.suggestion.0");
                        return current != nullptr &&
                               read_bool(current.Get(),
                                         UIA_SelectionItemIsSelectedPropertyId);
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] Down highlights the first path suggestion\n",
                            keyboard_selected ? "PASS" : "FAIL");
                check(keyboard_selected,
                      "keyboard navigation updates the accessible suggestion selection");

                check(invoke(suggestion.Get()),
                      "a path suggestion accepts an invoke request");
                const bool suggestion_opened = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_by_id(automation.Get(), window.Get(),
                                       L"pane.primary.list");
                        return current != nullptr &&
                               same_text(read_string(current.Get(), UIA_NamePropertyId),
                                         folder + L"\\Folder");
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] invoking a path suggestion opens that folder\n",
                            suggestion_opened ? "PASS" : "FAIL");
                check(suggestion_opened, "the suggested folder becomes the current folder");
                const bool cleared = wait_for_app(
                    [&] {
                        return find_by_id(automation.Get(), window.Get(),
                                          L"toolbar.suggestions") == nullptr &&
                               find_by_id(automation.Get(), window.Get(),
                                          L"toolbar.suggestion.0") == nullptr;
                    },
                    kActionTimeoutMs, process);
                check(cleared, "the suggestion list closes after navigating");
            } else {
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                const bool dismissed = wait_for_app(
                    [&] {
                        return find_by_id(automation.Get(), window.Get(),
                                          L"toolbar.suggestions") == nullptr;
                    },
                    kActionTimeoutMs, process);
                check(dismissed, "Escape removes closed suggestions from the tree");
            }
        }
    }

    address = find_by_id(automation.Get(), window.Get(), L"toolbar.path");
    check(set_value(address.Get(), folder),
          "the address field returns to the fixture root after completion");
    check(wait_for_app(
              [&] {
                  ComPtr<IUIAutomationElement> current =
                      find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
                  return current != nullptr &&
                         same_text(read_string(current.Get(), UIA_NamePropertyId), folder);
              },
              kActionTimeoutMs, process),
          "the fixture root is listed again after the completion test");

    ComPtr<IUIAutomationElement> new_tab =
        find_by_id(automation.Get(), window.Get(), L"tab.new");
    check(invoke(new_tab.Get()), "the new tab button accepts an invoke request");
    ComPtr<IUIAutomationElement> second_tab;
    const bool tab_created = wait_for_app(
        [&] {
            second_tab = find_by_id(automation.Get(), window.Get(), L"tab.1");
            return second_tab != nullptr;
        },
        kActionTimeoutMs, process);
    std::printf("[ %s ] a second tab appears\n", tab_created ? "PASS" : "FAIL");
    check(tab_created, "invoking the new tab button creates a tab");

    ComPtr<IUIAutomationElement> first_tab =
        find_by_id(automation.Get(), window.Get(), L"tab.0");
    check(select(first_tab.Get()), "the first tab accepts a selection request");
    const bool tab_switched = wait_for_app(
        [&] { return selected(first_tab.Get()) && !selected(second_tab.Get()); },
        kActionTimeoutMs, process);
    std::printf("[ %s ] switching tabs moves the tab selection\n",
                tab_switched ? "PASS" : "FAIL");
    check(tab_switched, "the previous tab stops reporting itself as selected");

    new_tab = find_by_id(automation.Get(), window.Get(), L"tab.new");
    check(invoke(new_tab.Get()), "the new tab button still accepts an invoke request");
    ComPtr<IUIAutomationElement> third_tab;
    const bool third_tab_created = wait_for_app(
        [&] {
            third_tab = find_by_id(automation.Get(), window.Get(), L"tab.2");
            return third_tab != nullptr;
        },
        kActionTimeoutMs, process);
    check(third_tab_created, "a third tab appears");
    const bool selection_refreshed = wait_for_app(
        [&] { return selected(third_tab.Get()) && !selected(first_tab.Get()); },
        kActionTimeoutMs, process);
    std::printf("[ %s ] a structural refresh keeps the tab selection accurate\n",
                selection_refreshed ? "PASS" : "FAIL");
    check(selection_refreshed, "the old tab no longer reports itself as selected");

    if (native_window != nullptr) {
        const HWND app_window = reinterpret_cast<HWND>(native_window);

        // Renaming a folder from one tab must follow it in every other tab
        // that had the folder open, including the address and row list.
        {
            const std::filesystem::path follow_source =
                std::filesystem::path(folder) / L"rename-follow";
            const std::filesystem::path follow_target =
                std::filesystem::path(folder) / L"rename-follow-renamed";
            std::error_code follow_cleanup;
            std::filesystem::remove_all(follow_target, follow_cleanup);
            std::filesystem::remove_all(follow_source, follow_cleanup);
            std::filesystem::create_directories(follow_source, follow_cleanup);
            {
                std::ofstream file(follow_source / L"inside.txt", std::ios::binary);
                file << "inside\n";
            }

            const auto list_now = [&]() -> ComPtr<IUIAutomationElement> {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                return current != nullptr
                           ? find_by_id(automation.Get(), current.Get(),
                                        L"pane.primary.list")
                           : nullptr;
            };
            const auto list_shows = [&](const std::wstring& expected) {
                ComPtr<IUIAutomationElement> list = list_now();
                return list != nullptr &&
                       same_text(read_string(list.Get(), UIA_NamePropertyId), expected);
            };
            const auto row_exists = [&](const std::wstring& name) {
                ComPtr<IUIAutomationElement> list = list_now();
                if (list == nullptr) {
                    return false;
                }
                for (const ComPtr<IUIAutomationElement>& candidate :
                     children(automation.Get(), list.Get())) {
                    if (same_text(read_string(candidate.Get(), UIA_NamePropertyId),
                                  name)) {
                        return true;
                    }
                }
                return false;
            };
            const auto find_row = [&](const std::wstring& name) {
                ComPtr<IUIAutomationElement> row;
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> list = list_now();
                        if (list == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& candidate :
                             children(automation.Get(), list.Get())) {
                            if (same_text(read_string(candidate.Get(),
                                                      UIA_NamePropertyId),
                                          name)) {
                                row = candidate;
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
                return row;
            };

            ComPtr<IUIAutomationElement> follow_row = find_row(L"rename-follow");
            check(follow_row != nullptr,
                  "a folder created outside the app appears in the list");
            if (follow_row != nullptr) {
                ComPtr<IUIAutomationElement> follow_path =
                    find_by_id(automation.Get(), window.Get(), L"toolbar.path");
                check(set_value(follow_path.Get(), follow_source.wstring()),
                      "the address bar opens the new folder");
                const bool opened = wait_for_app(
                    [&] { return list_shows(follow_source.wstring()); },
                    kActionTimeoutMs, process);
                check(opened, "the new folder opens in the active tab");

                ComPtr<IUIAutomationElement> root_tab =
                    find_by_id(automation.Get(), window.Get(), L"tab.0");
                check(invoke(root_tab.Get()),
                      "the first tab accepts an invoke request");
                const bool root_back = wait_for_app(
                    [&] { return list_shows(folder); }, kActionTimeoutMs, process);
                check(root_back, "the first tab reports the fixture root again");

                // The first tab was inactive while the folder was created, so
                // activating it must refresh its listing on its own.
                follow_row = find_row(L"rename-follow");
                check(follow_row != nullptr,
                      "the folder is listed in the first tab");
                if (follow_row != nullptr) {
                    check(select(follow_row.Get()),
                          "the folder accepts a selection request");
                    PostMessageW(app_window, WM_KEYDOWN, VK_F2, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_F2, 0);
                    ComPtr<IUIAutomationElement> follow_editor;
                    const bool follow_editor_ready = wait_for_app(
                        [&] {
                            follow_editor =
                                find_by_id(automation.Get(), window.Get(),
                                           L"rename.editor");
                            return follow_editor != nullptr;
                        },
                        kActionTimeoutMs, process);
                    check(follow_editor_ready,
                          "F2 opens the rename editor for the folder");
                    if (follow_editor_ready) {
                        check(set_value(follow_editor.Get(),
                                        L"rename-follow-renamed"),
                              "the folder editor accepts the new name");
                        PostMessageW(app_window, WM_KEYDOWN, VK_RETURN, 0);
                        PostMessageW(app_window, WM_KEYUP, VK_RETURN, 0);
                    }
                }
                const bool follow_renamed = wait_for_app(
                    [&] {
                        return std::filesystem::exists(follow_target / L"inside.txt");
                    },
                    kActionTimeoutMs, process);
                check(follow_renamed,
                      "renaming a folder on disk moves its contents");

                ComPtr<IUIAutomationElement> follow_tab =
                    find_by_id(automation.Get(), window.Get(), L"tab.2");
                check(invoke(follow_tab.Get()),
                      "the tab inside the folder accepts an invoke request");
                const bool followed = wait_for_app(
                    [&] {
                        return list_shows(follow_target.wstring()) &&
                               row_exists(L"inside.txt");
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] renaming a folder is followed by the tab inside it\n",
                            followed ? "PASS" : "FAIL");
                check(followed, "the tab inside the renamed folder follows it");

                ComPtr<IUIAutomationElement> return_path =
                    find_by_id(automation.Get(), window.Get(), L"toolbar.path");
                check(set_value(return_path.Get(), folder),
                      "the active tab returns to the fixture root");
                const bool return_ready = wait_for_app(
                    [&] { return list_shows(folder); }, kActionTimeoutMs, process);
                check(return_ready, "the fixture root is listed again");

                std::filesystem::remove_all(follow_target, follow_cleanup);
                wait_for_app(
                    [&] { return !row_exists(L"rename-follow-renamed"); },
                    kActionTimeoutMs, process);

                // The focus cycle below starts from the tab strip.
                ComPtr<IUIAutomationElement> focus_tab =
                    find_by_id(automation.Get(), window.Get(), L"tab.2");
                check(invoke(focus_tab.Get()),
                      "the active tab can be focused through UI Automation");
            }
        }

        const auto tap_tab = [&] {
            PostMessageW(app_window, WM_KEYDOWN, VK_TAB, 0);
            PostMessageW(app_window, WM_KEYUP, VK_TAB, 0);
        };

        tap_tab();
        bool path_focused = false;
        const bool path_focused_ready = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> path =
                    find_by_id(automation.Get(), current.Get(), L"toolbar.path");
                path_focused = keyboard_focused(path.Get());
                return path_focused;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] Tab moves focus from the tabs to the address bar\n",
                    path_focused_ready ? "PASS" : "FAIL");
        check(path_focused_ready, "the address bar reports keyboard focus after Tab");

        tap_tab();
        bool sidebar_focused = false;
        const bool sidebar_focused_ready = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> sidebar =
                    find_by_id(automation.Get(), current.Get(), L"sidebar");
                sidebar_focused = any_child_focused(automation.Get(), sidebar.Get());
                return sidebar_focused;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] Tab moves focus from the address bar to the sidebar\n",
                    sidebar_focused_ready ? "PASS" : "FAIL");
        check(sidebar_focused_ready, "a sidebar place reports keyboard focus after Tab");

        if (sidebar_focused_ready) {
            PostMessageW(app_window, WM_KEYDOWN, VK_APPS, 0);
            PostMessageW(app_window, WM_KEYUP, VK_APPS, 0);
            ComPtr<IUIAutomationElement> sidebar_menu;
            const bool sidebar_menu_opened = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    sidebar_menu = find_by_id(automation.Get(), current.Get(), L"menu");
                    return sidebar_menu != nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] the Menu key opens the sidebar place menu\n",
                        sidebar_menu_opened ? "PASS" : "FAIL");
            check(sidebar_menu_opened, "the Menu key opens a menu for the focused place");
            if (sidebar_menu_opened) {
                const std::vector<ComPtr<IUIAutomationElement>> place_items =
                    children(automation.Get(), sidebar_menu.Get());
                bool place_actions = place_items.size() >= 7;
                for (const ComPtr<IUIAutomationElement>& item : place_items) {
                    if (item == nullptr) {
                        place_actions = false;
                        break;
                    }
                    const std::wstring name =
                        read_string(item.Get(), UIA_NamePropertyId);
                    // Paste is shown disabled when the clipboard has no files.
                    const bool optional_paste =
                        name == L"Paste" || name == L"Pegar";
                    if (name.empty() ||
                        (!optional_paste &&
                         !read_bool(item.Get(), UIA_IsEnabledPropertyId))) {
                        place_actions = false;
                        break;
                    }
                }
                std::printf("[ %s ] the place menu offers folder actions\n",
                            place_actions ? "PASS" : "FAIL");
                check(place_actions,
                      "a sidebar place exposes its full set of folder actions");
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                const bool sidebar_menu_closed = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        return current != nullptr &&
                               find_by_id(automation.Get(), current.Get(), L"menu") == nullptr;
                    },
                    kActionTimeoutMs, process);
                check(sidebar_menu_closed, "Escape closes the sidebar menu");
            }
        }

        tap_tab();
        bool list_focused = false;
        const bool list_focused_ready = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> current_list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                list_focused = keyboard_focused(current_list.Get()) ||
                               any_child_focused(automation.Get(), current_list.Get());
                return list_focused;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] Tab moves focus from the sidebar to the file list\n",
                    list_focused_ready ? "PASS" : "FAIL");
        check(list_focused_ready, "the file list reports keyboard focus after Tab");

        tap_tab();
        bool tabs_focused = false;
        const bool tabs_focused_ready = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> tabs =
                    find_by_id(automation.Get(), current.Get(), L"tabs");
                tabs_focused = any_child_focused(automation.Get(), tabs.Get());
                return tabs_focused;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] Tab wraps from the file list to the tabs\n",
                    tabs_focused_ready ? "PASS" : "FAIL");
        check(tabs_focused_ready, "the active tab reports keyboard focus after Tab");

        if (tabs_focused_ready) {
            PostMessageW(app_window, WM_KEYDOWN, VK_APPS, 0);
            PostMessageW(app_window, WM_KEYUP, VK_APPS, 0);
            const bool tab_menu_opened = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(), L"menu") != nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] the Menu key opens the tab menu\n",
                        tab_menu_opened ? "PASS" : "FAIL");
            check(tab_menu_opened, "the Menu key opens a menu for the focused tab");
            if (tab_menu_opened) {
                ComPtr<IUIAutomationElement> tab_menu =
                    find_by_id(automation.Get(), window.Get(), L"menu");
                bool reopen_item_found = false;
                bool reopen_item_enabled = true;
                if (tab_menu != nullptr) {
                    for (const ComPtr<IUIAutomationElement>& item :
                         children(automation.Get(), tab_menu.Get())) {
                        const std::wstring name =
                            read_string(item.Get(), UIA_NamePropertyId);
                        if (name == L"Reopen closed tab" ||
                            name == L"Reabrir pesta\u00F1a cerrada") {
                            reopen_item_found = true;
                            reopen_item_enabled =
                                read_bool(item.Get(), UIA_IsEnabledPropertyId);
                            break;
                        }
                    }
                }
                std::printf("[ %s ] the tab menu offers Reopen closed tab\n",
                            reopen_item_found ? "PASS" : "FAIL");
                check(reopen_item_found,
                      "a tab menu exposes Reopen closed tab");
                check(!reopen_item_enabled,
                      "Reopen closed tab is disabled before any tab closes");

                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                const bool tab_menu_closed = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        return current != nullptr &&
                               find_by_id(automation.Get(), current.Get(), L"menu") == nullptr;
                    },
                    kActionTimeoutMs, process);
                check(tab_menu_closed, "Escape closes the tab menu");

                if (tab_menu_closed) {
                    // Close the active tab through its menu, then bring it back.
                    PostMessageW(app_window, WM_KEYDOWN, VK_APPS, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_APPS, 0);
                    ComPtr<IUIAutomationElement> close_menu;
                    const bool close_menu_opened = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            if (current == nullptr) {
                                return false;
                            }
                            close_menu = find_by_id(automation.Get(), current.Get(),
                                                    L"menu");
                            return close_menu != nullptr;
                        },
                        kActionTimeoutMs, process);
                    ComPtr<IUIAutomationElement> close_item;
                    if (close_menu_opened) {
                        for (const ComPtr<IUIAutomationElement>& item :
                             children(automation.Get(), close_menu.Get())) {
                            const std::wstring name =
                                read_string(item.Get(), UIA_NamePropertyId);
                            if (name == L"Close tab" ||
                                name == L"Cerrar pesta\u00F1a") {
                                close_item = item;
                                break;
                            }
                        }
                    }
                    const bool tab_close_invoked =
                        close_item != nullptr && invoke(close_item.Get());
                    check(tab_close_invoked,
                          "the tab menu closes the active tab");
                    const bool tab_removed = tab_close_invoked && wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            return current != nullptr &&
                                   find_by_id(automation.Get(), current.Get(),
                                              L"tab.2") == nullptr;
                        },
                        kActionTimeoutMs, process);
                    std::printf("[ %s ] the tab menu closes the active tab\n",
                                tab_removed ? "PASS" : "FAIL");
                    check(tab_removed, "the closed tab leaves the strip");

                    if (tab_removed) {
                        PostMessageW(app_window, WM_KEYDOWN, VK_APPS, 0);
                        PostMessageW(app_window, WM_KEYUP, VK_APPS, 0);
                        ComPtr<IUIAutomationElement> reopen_menu;
                        const bool reopen_menu_opened = wait_for_app(
                            [&] {
                                ComPtr<IUIAutomationElement> current =
                                    find_window(automation.Get(), process.id());
                                if (current == nullptr) {
                                    return false;
                                }
                                reopen_menu = find_by_id(automation.Get(),
                                                         current.Get(), L"menu");
                                return reopen_menu != nullptr;
                            },
                            kActionTimeoutMs, process);
                        ComPtr<IUIAutomationElement> reopen_item;
                        if (reopen_menu_opened) {
                            for (const ComPtr<IUIAutomationElement>& item :
                                 children(automation.Get(), reopen_menu.Get())) {
                                const std::wstring name =
                                    read_string(item.Get(), UIA_NamePropertyId);
                                if ((name == L"Reopen closed tab" ||
                                     name == L"Reabrir pesta\u00F1a cerrada") &&
                                    read_bool(item.Get(), UIA_IsEnabledPropertyId)) {
                                    reopen_item = item;
                                    break;
                                }
                            }
                        }
                        const bool reopen_invoked =
                            reopen_item != nullptr && invoke(reopen_item.Get());
                        check(reopen_invoked,
                              "Reopen closed tab accepts an invoke request");
                        const bool tab_restored = reopen_invoked && wait_for_app(
                            [&] {
                                ComPtr<IUIAutomationElement> current =
                                    find_window(automation.Get(), process.id());
                                if (current == nullptr) {
                                    return false;
                                }
                                ComPtr<IUIAutomationElement> restored =
                                    find_by_id(automation.Get(), current.Get(),
                                               L"tab.2");
                                return restored != nullptr && selected(restored.Get());
                            },
                            kActionTimeoutMs, process);
                        std::printf("[ %s ] Reopen closed tab restores the tab\n",
                                    tab_restored ? "PASS" : "FAIL");
                        check(tab_restored,
                              "the closed tab returns as the active tab");
                        if (tab_restored) {
                            const auto open_menu =
                                [&]() -> ComPtr<IUIAutomationElement> {
                                PostMessageW(app_window, WM_KEYDOWN, VK_APPS, 0);
                                PostMessageW(app_window, WM_KEYUP, VK_APPS, 0);
                                ComPtr<IUIAutomationElement> opened;
                                wait_for_app(
                                    [&] {
                                        ComPtr<IUIAutomationElement> current =
                                            find_window(automation.Get(), process.id());
                                        if (current == nullptr) {
                                            return false;
                                        }
                                        opened = find_by_id(automation.Get(),
                                                            current.Get(), L"menu");
                                        return opened != nullptr;
                                    },
                                    kActionTimeoutMs, process);
                                return opened;
                            };
                            const auto find_item =
                                [&](IUIAutomationElement* menu,
                                    std::wstring_view english,
                                    std::wstring_view spanish)
                                -> ComPtr<IUIAutomationElement> {
                                if (menu == nullptr) {
                                    return {};
                                }
                                for (const ComPtr<IUIAutomationElement>& item :
                                     children(automation.Get(), menu)) {
                                    const std::wstring name =
                                        read_string(item.Get(), UIA_NamePropertyId);
                                    if (name == english || name == spanish) {
                                        return item;
                                    }
                                }
                                return {};
                            };

                            ComPtr<IUIAutomationElement> menu = open_menu();
                            ComPtr<IUIAutomationElement> move_left = find_item(
                                menu.Get(), L"Move tab left",
                                L"Mover pesta\u00F1a a la izquierda");
                            ComPtr<IUIAutomationElement> move_right = find_item(
                                menu.Get(), L"Move tab right",
                                L"Mover pesta\u00F1a a la derecha");
                            const bool left_enabled =
                                move_left != nullptr &&
                                read_bool(move_left.Get(), UIA_IsEnabledPropertyId);
                            const bool right_disabled =
                                move_right != nullptr &&
                                !read_bool(move_right.Get(), UIA_IsEnabledPropertyId);
                            std::printf(
                                "[ %s ] the tab menu offers Move tab left and right\n",
                                left_enabled && right_disabled ? "PASS" : "FAIL");
                            check(left_enabled && right_disabled,
                                  "the tab move items follow the strip edges");

                            const bool moved_left =
                                left_enabled && invoke(move_left.Get());
                            const bool left_active = moved_left && wait_for_app(
                                [&] {
                                    ComPtr<IUIAutomationElement> current =
                                        find_window(automation.Get(), process.id());
                                    if (current == nullptr) {
                                        return false;
                                    }
                                    ComPtr<IUIAutomationElement> moved =
                                        find_by_id(automation.Get(), current.Get(),
                                                   L"tab.1");
                                    ComPtr<IUIAutomationElement> last =
                                        find_by_id(automation.Get(), current.Get(),
                                                   L"tab.2");
                                    return moved != nullptr && selected(moved.Get()) &&
                                           last != nullptr && !selected(last.Get());
                                },
                                kActionTimeoutMs, process);
                            std::printf("[ %s ] Move tab left moves the active tab\n",
                                        left_active ? "PASS" : "FAIL");
                            check(left_active, "the active tab moves one position left");

                            if (left_active) {
                                menu = open_menu();
                                move_right = find_item(
                                    menu.Get(), L"Move tab right",
                                    L"Mover pesta\u00F1a a la derecha");
                                const bool moved_right =
                                    move_right != nullptr &&
                                    read_bool(move_right.Get(),
                                              UIA_IsEnabledPropertyId) &&
                                    invoke(move_right.Get());
                                const bool right_active = moved_right && wait_for_app(
                                    [&] {
                                        ComPtr<IUIAutomationElement> current =
                                            find_window(automation.Get(), process.id());
                                        if (current == nullptr) {
                                            return false;
                                        }
                                        ComPtr<IUIAutomationElement> restored =
                                            find_by_id(automation.Get(), current.Get(),
                                                       L"tab.2");
                                        return restored != nullptr &&
                                               selected(restored.Get());
                                    },
                                    kActionTimeoutMs, process);
                                std::printf(
                                    "[ %s ] Move tab right returns the active tab\n",
                                    right_active ? "PASS" : "FAIL");
                                check(right_active,
                                      "the active tab moves one position right");
                            }
                        }
                    }
                }
            }
        }

        // The tab menu must act on the folder the active tab is showing now,
        // not the folder it had when its state was last stored.
        {
            ComPtr<IUIAutomationElement> path_field =
                find_by_id(automation.Get(), window.Get(), L"toolbar.path");
            check(set_value(path_field.Get(), folder + L"\\Folder"),
                  "the active tab navigates into a subfolder for the menu test");
            const bool in_subfolder = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> list =
                        find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                    return list != nullptr &&
                           same_text(read_string(list.Get(), UIA_NamePropertyId),
                                     folder + L"\\Folder");
                },
                kActionTimeoutMs, process);
            check(in_subfolder, "the subfolder is listed before the tab menu opens");

            ComPtr<IUIAutomationElement> active_tab_node =
                find_by_id(automation.Get(), window.Get(), L"tab.2");
            const std::wstring tab_label =
                active_tab_node != nullptr
                    ? read_string(active_tab_node.Get(), UIA_NamePropertyId)
                    : std::wstring();
            const std::wstring tab_help =
                active_tab_node != nullptr
                    ? read_string(active_tab_node.Get(), UIA_HelpTextPropertyId)
                    : std::wstring();
            const bool tab_label_current =
                active_tab_node != nullptr && tab_label == L"Folder" &&
                same_text(tab_help, folder + L"\\Folder");
            std::printf("[ %s ] the active tab announces the folder on screen\n",
                        tab_label_current ? "PASS" : "FAIL");
            check(tab_label_current,
                  "the active tab reports its current folder to UI Automation");

            ComPtr<IUIAutomationElement> menu;
            bool menu_opened = false;
            ComPtr<IUIAutomationElement> tab_two =
                find_by_id(automation.Get(), window.Get(), L"tab.2");
            if (tab_two != nullptr) {
                const RECT bounds = read_rect(tab_two.Get());
                POINT point{ (bounds.left + bounds.right) / 2,
                             (bounds.top + bounds.bottom) / 2 };
                ScreenToClient(app_window, &point);
                const LPARAM position = MAKELPARAM(point.x, point.y);
                PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, position);
                PostMessageW(app_window, WM_RBUTTONUP, 0, position);
                menu_opened = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        menu = find_by_id(automation.Get(), current.Get(), L"menu");
                        return menu != nullptr;
                    },
                    kActionTimeoutMs, process);
            }
            std::printf("[ %s ] right-clicking the active tab opens its menu\n",
                        menu_opened ? "PASS" : "FAIL");
            check(menu_opened, "the active tab opens its menu from a right-click");

            ComPtr<IUIAutomationElement> duplicate_item;
            if (menu != nullptr) {
                for (const ComPtr<IUIAutomationElement>& item :
                     children(automation.Get(), menu.Get())) {
                    const std::wstring name = read_string(item.Get(), UIA_NamePropertyId);
                    if (name == L"Duplicate tab" || name == L"Duplicar pesta\u00F1a") {
                        duplicate_item = item;
                        break;
                    }
                }
            }
            const bool duplicate_invoked =
                duplicate_item != nullptr && invoke(duplicate_item.Get());
            check(duplicate_invoked, "Duplicate tab accepts an invoke request");
            const bool duplicated = duplicate_invoked && wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> duplicate =
                        find_by_id(automation.Get(), current.Get(), L"tab.3");
                    ComPtr<IUIAutomationElement> list =
                        find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                    return duplicate != nullptr && selected(duplicate.Get()) &&
                           list != nullptr &&
                           same_text(read_string(list.Get(), UIA_NamePropertyId),
                                     folder + L"\\Folder");
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] Duplicate tab keeps the tab's current folder\n",
                        duplicated ? "PASS" : "FAIL");
            check(duplicated, "the duplicated tab opens the folder on screen");

            if (duplicated) {
                ComPtr<IUIAutomationElement> tab_three =
                    find_by_id(automation.Get(), window.Get(), L"tab.3");
                ComPtr<IUIAutomationElement> close_menu;
                bool close_menu_opened = false;
                if (tab_three != nullptr) {
                    const RECT bounds = read_rect(tab_three.Get());
                    POINT point{ (bounds.left + bounds.right) / 2,
                                 (bounds.top + bounds.bottom) / 2 };
                    ScreenToClient(app_window, &point);
                    const LPARAM position = MAKELPARAM(point.x, point.y);
                    PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, position);
                    PostMessageW(app_window, WM_RBUTTONUP, 0, position);
                    close_menu_opened = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            if (current == nullptr) {
                                return false;
                            }
                            close_menu =
                                find_by_id(automation.Get(), current.Get(), L"menu");
                            return close_menu != nullptr;
                        },
                        kActionTimeoutMs, process);
                }
                ComPtr<IUIAutomationElement> close_item;
                if (close_menu != nullptr) {
                    for (const ComPtr<IUIAutomationElement>& item :
                         children(automation.Get(), close_menu.Get())) {
                        const std::wstring name =
                            read_string(item.Get(), UIA_NamePropertyId);
                        if (name == L"Close tab" || name == L"Cerrar pesta\u00F1a") {
                            close_item = item;
                            break;
                        }
                    }
                }
                const bool closed = close_item != nullptr && invoke(close_item.Get()) &&
                                    wait_for_app(
                                        [&] {
                                            ComPtr<IUIAutomationElement> current =
                                                find_window(automation.Get(), process.id());
                                            if (current == nullptr) {
                                                return false;
                                            }
                                            ComPtr<IUIAutomationElement> gone =
                                                find_by_id(automation.Get(), current.Get(),
                                                           L"tab.3");
                                            ComPtr<IUIAutomationElement> back =
                                                find_by_id(automation.Get(), current.Get(),
                                                           L"tab.2");
                                            return gone == nullptr && back != nullptr &&
                                                   selected(back.Get());
                                        },
                                        kActionTimeoutMs, process);
                check(closed && close_menu_opened,
                      "the duplicate closes and the previous tab stays active");

                path_field = find_by_id(automation.Get(), window.Get(), L"toolbar.path");
                check(set_value(path_field.Get(), folder),
                      "the active tab returns to the fixture root");
                const bool back_at_root = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> list =
                            find_by_id(automation.Get(), current.Get(),
                                       L"pane.primary.list");
                        return list != nullptr &&
                               same_text(read_string(list.Get(), UIA_NamePropertyId),
                                         folder);
                    },
                    kActionTimeoutMs, process);
                check(back_at_root, "the fixture root returns after the duplicate test");
            }
        }

        // Right-clicking the column header opens the sort and column menu.
        {
            ComPtr<IUIAutomationElement> header_list =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
            if (header_list != nullptr) {
                const RECT bounds = read_rect(header_list.Get());
                POINT point{ (bounds.left + bounds.right) / 2, bounds.top + 10 };
                ScreenToClient(app_window, &point);
                const LPARAM position = MAKELPARAM(point.x, point.y);
                PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, position);
                PostMessageW(app_window, WM_RBUTTONUP, 0, position);
                ComPtr<IUIAutomationElement> header_menu;
                const bool header_menu_opened = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        header_menu =
                            find_by_id(automation.Get(), current.Get(), L"menu");
                        return header_menu != nullptr;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] right-clicking the column header opens its menu\n",
                            header_menu_opened ? "PASS" : "FAIL");
                check(header_menu_opened, "the column header exposes a sort and column menu");
                if (header_menu_opened) {
                    const std::vector<ComPtr<IUIAutomationElement>> header_items =
                        children(automation.Get(), header_menu.Get());
                    const auto header_has = [&](std::wstring_view english,
                                                std::wstring_view spanish) {
                        for (const ComPtr<IUIAutomationElement>& item : header_items) {
                            const std::wstring name =
                                read_string(item.Get(), UIA_NamePropertyId);
                            if (name.starts_with(english) || name.starts_with(spanish)) {
                                return read_bool(item.Get(), UIA_IsEnabledPropertyId);
                            }
                        }
                        return false;
                    };
                    const bool header_actions =
                        header_has(L"Sort by name", L"Ordenar por nombre") &&
                        header_has(L"Sort by date modified",
                                   L"Ordenar por fecha de modificaci\u00F3n") &&
                        header_has(L"Show type column", L"Mostrar columna de tipo") &&
                        header_has(L"Show date column", L"Mostrar columna de fecha") &&
                        header_has(L"Show size column", L"Mostrar columna de tama\u00F1o") &&
                        header_has(L"Reset column widths",
                                   L"Restablecer anchos de columna");
                    std::printf("[ %s ] the header menu offers sort and column actions\n",
                                header_actions ? "PASS" : "FAIL");
                    check(header_actions,
                          "the header menu lists sorting, column visibility and reset");

                    // Hiding the size column must remove its accessible header,
                    // and showing it again must bring the button back.
                    const auto find_size_toggle = [&](IUIAutomationElement* menu_element) {
                        ComPtr<IUIAutomationElement> found;
                        for (const ComPtr<IUIAutomationElement>& item :
                             children(automation.Get(), menu_element)) {
                            const std::wstring name =
                                read_string(item.Get(), UIA_NamePropertyId);
                            if (name.starts_with(L"Show size column") ||
                                name.starts_with(L"Mostrar columna de tama\u00F1o")) {
                                found = item;
                                break;
                            }
                        }
                        return found;
                    };
                    const auto toggle_pattern_for = [&](IUIAutomationElement* element) {
                        ComPtr<IUnknown> unknown;
                        ComPtr<IUIAutomationTogglePattern> pattern;
                        if (element != nullptr &&
                            SUCCEEDED(element->GetCurrentPattern(UIA_TogglePatternId, &unknown)) &&
                            unknown != nullptr && SUCCEEDED(unknown.As(&pattern))) {
                            return pattern;
                        }
                        return ComPtr<IUIAutomationTogglePattern>{};
                    };
                    // 0 = headers not ready, 1 = ready without Size, 2 = ready
                    // with Size.
                    const auto header_state = [&]() -> int {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return 0;
                        }
                        ComPtr<IUIAutomationElement> group =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.columns");
                        if (group == nullptr) {
                            return 0;
                        }
                        bool has_name = false;
                        bool has_size = false;
                        for (const ComPtr<IUIAutomationElement>& button :
                             children(automation.Get(), group.Get())) {
                            const std::wstring name =
                                read_string(button.Get(), UIA_NamePropertyId);
                            has_name = has_name || name == L"Name" || name == L"Nombre";
                            has_size = has_size || name == L"Size" || name == L"Tama\u00F1o";
                        }
                        if (!has_name) {
                            return 0;
                        }
                        return has_size ? 2 : 1;
                    };
                    const int initial_state = header_state();
                    ComPtr<IUIAutomationElement> size_toggle =
                        find_size_toggle(header_menu.Get());
                    check(size_toggle != nullptr,
                          "the size column has a visibility action");
                    ComPtr<IUIAutomationTogglePattern> size_pattern =
                        toggle_pattern_for(size_toggle.Get());
                    ToggleState size_state = ToggleState_Indeterminate;
                    const bool size_state_read =
                        size_pattern != nullptr &&
                        SUCCEEDED(size_pattern->get_CurrentToggleState(&size_state));
                    std::printf("[ %s ] a column visibility item exposes TogglePattern\n",
                                size_state_read ? "PASS" : "FAIL");
                    check(size_state_read,
                          "checkable menu items publish their toggle state");
                    check(size_state_read &&
                              size_state == (initial_state == 2 ? ToggleState_On
                                                                : ToggleState_Off),
                          "the toggle state matches the visible column");

                    // Commands without a checkable state must not advertise the
                    // pattern, otherwise a screen reader would offer a toggle
                    // that does nothing.
                    bool non_toggle_has_pattern = true;
                    for (const ComPtr<IUIAutomationElement>& item :
                         children(automation.Get(), header_menu.Get())) {
                        const std::wstring name =
                            read_string(item.Get(), UIA_NamePropertyId);
                        if (name.starts_with(L"Reset column widths") ||
                            name.starts_with(L"Restablecer anchos de columna")) {
                            non_toggle_has_pattern = read_bool(
                                item.Get(), UIA_IsTogglePatternAvailablePropertyId);
                            break;
                        }
                    }
                    std::printf("[ %s ] plain menu items do not expose TogglePattern\n",
                                non_toggle_has_pattern ? "FAIL" : "PASS");
                    check(!non_toggle_has_pattern,
                          "only checkable menu commands publish TogglePattern");

                    if (size_pattern != nullptr && initial_state != 0 &&
                        SUCCEEDED(size_pattern->Toggle())) {
                        const int expected = initial_state == 2 ? 1 : 2;
                        const bool toggled = wait_for_app(
                            [&] { return header_state() == expected; },
                            kActionTimeoutMs, process);
                        std::printf("[ %s ] the size column toggle updates its header\n",
                                    toggled ? "PASS" : "FAIL");
                        check(toggled,
                              "the accessible headers follow the visible columns");

                        ComPtr<IUIAutomationElement> restored_list =
                            find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
                        if (restored_list != nullptr) {
                            const RECT list_bounds = read_rect(restored_list.Get());
                            POINT second_point{ (list_bounds.left + list_bounds.right) / 2,
                                                list_bounds.top + 10 };
                            ScreenToClient(app_window, &second_point);
                            const LPARAM second_position =
                                MAKELPARAM(second_point.x, second_point.y);
                            PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, second_position);
                            PostMessageW(app_window, WM_RBUTTONUP, 0, second_position);
                            ComPtr<IUIAutomationElement> second_menu;
                            if (wait_for_app(
                                    [&] {
                                        second_menu = find_by_id(
                                            automation.Get(), window.Get(), L"menu");
                                        return second_menu != nullptr;
                                    },
                                    kActionTimeoutMs, process)) {
                                ComPtr<IUIAutomationElement> second_toggle =
                                    find_size_toggle(second_menu.Get());
                                ComPtr<IUIAutomationTogglePattern> second_pattern =
                                    toggle_pattern_for(second_toggle.Get());
                                const bool restored =
                                    second_pattern != nullptr &&
                                    SUCCEEDED(second_pattern->Toggle()) &&
                                    wait_for_app(
                                        [&] { return header_state() == initial_state; },
                                        kActionTimeoutMs, process);
                                std::printf("[ %s ] the size column returns to its previous state\n",
                                            restored ? "PASS" : "FAIL");
                                check(restored, "the size header returns after the second toggle");
                            }
                        }
                    }
                    PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                    wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            return current != nullptr &&
                                   find_by_id(automation.Get(), current.Get(), L"menu") ==
                                       nullptr;
                        },
                        kActionTimeoutMs, process);
                }
            }
        }

        // Search runs on the tab worker and updates the list in place. This
        // covers the folder menu entry and the relative names in the results.
        ComPtr<IUIAutomationElement> search_list =
            find_by_id(automation.Get(), window.Get(), L"pane.primary.list");
        if (search_list != nullptr) {
            const RECT bounds = read_rect(search_list.Get());
            POINT point{ (bounds.left + bounds.right) / 2, bounds.bottom - 24 };
            ScreenToClient(app_window, &point);
            const LPARAM position = MAKELPARAM(point.x, point.y);
            PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, position);
            PostMessageW(app_window, WM_RBUTTONUP, 0, position);
            ComPtr<IUIAutomationElement> background_menu;
            const bool background_menu_opened = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    background_menu =
                        find_by_id(automation.Get(), current.Get(), L"menu");
                    return background_menu != nullptr;
                },
                kActionTimeoutMs, process);
            std::printf(
                "[ %s ] right-clicking empty list space opens the folder menu\n",
                background_menu_opened ? "PASS" : "FAIL");
            check(background_menu_opened, "the folder menu opens from empty list space");

            bool terminal_listed = false;
            if (background_menu != nullptr) {
                for (const ComPtr<IUIAutomationElement>& item :
                     children(automation.Get(), background_menu.Get())) {
                    const std::wstring name = read_string(item.Get(), UIA_NamePropertyId);
                    if (name.find(L"Open in Terminal") != std::wstring::npos ||
                        name.find(L"Abrir en el Terminal") != std::wstring::npos) {
                        terminal_listed = read_bool(item.Get(), UIA_IsEnabledPropertyId);
                        break;
                    }
                }
            }
            std::printf("[ %s ] the folder menu offers a terminal in the folder\n",
                        terminal_listed ? "PASS" : "FAIL");
            check(terminal_listed, "the folder terminal action is exposed and enabled");

            bool properties_listed = false;
            if (background_menu != nullptr) {
                for (const ComPtr<IUIAutomationElement>& item :
                     children(automation.Get(), background_menu.Get())) {
                    const std::wstring name = read_string(item.Get(), UIA_NamePropertyId);
                    if (name == L"Properties" || name == L"Propiedades") {
                        properties_listed = read_bool(item.Get(), UIA_IsEnabledPropertyId);
                        break;
                    }
                }
            }
            std::printf("[ %s ] the folder menu offers the folder properties\n",
                        properties_listed ? "PASS" : "FAIL");
            check(properties_listed, "the current folder exposes its Windows Properties");

            bool search_invoked = false;
            if (background_menu != nullptr) {
                for (const ComPtr<IUIAutomationElement>& item :
                     children(automation.Get(), background_menu.Get())) {
                    const std::wstring name = read_string(item.Get(), UIA_NamePropertyId);
                    if (name.find(L"Search subfolders") != std::wstring::npos ||
                        name.find(L"Buscar en las subcarpetas") != std::wstring::npos) {
                        search_invoked = invoke(item.Get());
                        break;
                    }
                }
            }
            std::printf("[ %s ] the folder menu exposes the subfolder search\n",
                        search_invoked ? "PASS" : "FAIL");
            check(search_invoked, "the subfolder search action can be invoked");

            if (search_invoked) {
                Sleep(800);
                for (const wchar_t character : std::wstring(L"inside")) {
                    PostMessageW(app_window, WM_CHAR, character, 0);
                    Sleep(40);
                }
                bool nested_result = false;
                const bool search_found = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> results =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                        if (results == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), results.Get())) {
                            if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                          L"Folder\\inside.txt")) {
                                nested_result = true;
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] search returns a nested file by relative path\n",
                            search_found ? "PASS" : "FAIL");
                check(nested_result,
                      "a match below the current folder appears with its path");

                // A recursive search watches the whole tree, so a file created
                // in a subfolder appears without another query or a manual
                // refresh.
                const std::filesystem::path watched_file =
                    std::filesystem::path(folder) / L"Folder" / L"Many" /
                    L"inside-watched.txt";
                {
                    std::ofstream file(watched_file, std::ios::binary);
                    file << "watched";
                }
                const bool watched_result = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> results =
                            find_by_id(automation.Get(), current.Get(),
                                       L"pane.primary.list");
                        if (results == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), results.Get())) {
                            if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                          L"Folder\\Many\\inside-watched.txt")) {
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
                std::printf(
                    "[ %s ] a deep file appears in an active search automatically\n",
                    watched_result ? "PASS" : "FAIL");
                check(watched_result,
                      "a recursive search refreshes when a subfolder changes");
                std::error_code watched_error;
                std::filesystem::remove(watched_file, watched_error);

                // A search belongs to its tab. Switching away must not turn the
                // restored tab into an unfiltered folder listing.
                int search_tab_index = -1;
                for (int index = 0; index < 16; ++index) {
                    const std::wstring tab_id = L"tab." + std::to_wstring(index);
                    ComPtr<IUIAutomationElement> tab = find_by_id(
                        automation.Get(), window.Get(), tab_id.c_str());
                    if (tab != nullptr && selected(tab.Get())) {
                        search_tab_index = index;
                        break;
                    }
                }
                bool tab_roundtrip_found = false;
                if (search_tab_index >= 0) {
                    const int other_index = search_tab_index == 0 ? 1 : 0;
                    const std::wstring other_id = L"tab." + std::to_wstring(other_index);
                    const std::wstring search_id =
                        L"tab." + std::to_wstring(search_tab_index);
                    ComPtr<IUIAutomationElement> other_tab = find_by_id(
                        automation.Get(), window.Get(), other_id.c_str());
                    ComPtr<IUIAutomationElement> search_tab = find_by_id(
                        automation.Get(), window.Get(), search_id.c_str());
                    const bool switched_away =
                        other_tab != nullptr && select(other_tab.Get());
                    Sleep(300);
                    const bool switched_back =
                        switched_away && search_tab != nullptr &&
                        select(search_tab.Get());
                    if (switched_back) {
                        tab_roundtrip_found = wait_for_app(
                            [&] {
                                ComPtr<IUIAutomationElement> current =
                                    find_window(automation.Get(), process.id());
                                if (current == nullptr) {
                                    return false;
                                }
                                ComPtr<IUIAutomationElement> results = find_by_id(
                                    automation.Get(), current.Get(),
                                    L"pane.primary.list");
                                if (results == nullptr) {
                                    return false;
                                }
                                for (const ComPtr<IUIAutomationElement>& row :
                                     children(automation.Get(), results.Get())) {
                                    if (same_text(
                                            read_string(row.Get(), UIA_NamePropertyId),
                                            L"Folder\\inside.txt")) {
                                        return true;
                                    }
                                }
                                return false;
                            },
                            kActionTimeoutMs, process);
                        // UIA tab selection leaves focus on the tab strip; put it
                        // back on the result row before the Escape test.
                        if (tab_roundtrip_found) {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            ComPtr<IUIAutomationElement> results =
                                current != nullptr
                                    ? find_by_id(automation.Get(), current.Get(),
                                                 L"pane.primary.list")
                                    : nullptr;
                            if (results != nullptr) {
                                for (const ComPtr<IUIAutomationElement>& row :
                                     children(automation.Get(), results.Get())) {
                                    if (same_text(
                                            read_string(row.Get(), UIA_NamePropertyId),
                                            L"Folder\\inside.txt")) {
                                        select(row.Get());
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
                std::printf(
                    "[ %s ] switching tabs keeps the search results of the tab\n",
                    tab_roundtrip_found ? "PASS" : "FAIL");
                check(tab_roundtrip_found,
                      "the search query and results survive a tab round-trip");

                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                const bool search_closed = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> results =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                        if (results == nullptr) {
                            return false;
                        }
                        bool folder_row_back = false;
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), results.Get())) {
                            const std::wstring name =
                                read_string(row.Get(), UIA_NamePropertyId);
                            if (same_text(name, L"Folder\\inside.txt")) {
                                return false;
                            }
                            if (same_text(name, L"alpha.txt")) {
                                folder_row_back = true;
                            }
                        }
                        return folder_row_back;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] Escape leaves the search results\n",
                            search_closed ? "PASS" : "FAIL");
                check(search_closed, "Escape restores the folder after a search");

                // The same matcher serves recursive search: a fresh query with
                // a wildcard returns only names that match the whole pattern.
                {
                    ComPtr<IUIAutomationElement> current = find_window(
                        automation.Get(), process.id());
                    ComPtr<IUIAutomationElement> wildcard_list =
                        current != nullptr
                            ? find_by_id(automation.Get(), current.Get(), L"pane.primary.list")
                            : nullptr;
                    if (wildcard_list != nullptr) {
                        const RECT wildcard_bounds = read_rect(wildcard_list.Get());
                        POINT wildcard_point{
                            (wildcard_bounds.left + wildcard_bounds.right) / 2,
                            wildcard_bounds.bottom - 24 };
                        ScreenToClient(app_window, &wildcard_point);
                        const LPARAM wildcard_position =
                            MAKELPARAM(wildcard_point.x, wildcard_point.y);
                        PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, wildcard_position);
                        PostMessageW(app_window, WM_RBUTTONUP, 0, wildcard_position);
                        ComPtr<IUIAutomationElement> menu;
                        wait_for_app(
                            [&] {
                                ComPtr<IUIAutomationElement> window_now =
                                    find_window(automation.Get(), process.id());
                                menu = window_now != nullptr
                                           ? find_by_id(automation.Get(), window_now.Get(),
                                                        L"menu")
                                           : nullptr;
                                return menu != nullptr;
                            },
                            kActionTimeoutMs, process);
                        bool wildcard_search_started = false;
                        if (menu != nullptr) {
                            for (const ComPtr<IUIAutomationElement>& item :
                                 children(automation.Get(), menu.Get())) {
                                const std::wstring name =
                                    read_string(item.Get(), UIA_NamePropertyId);
                                if (name.find(L"Search subfolders") != std::wstring::npos ||
                                    name.find(L"Buscar en las subcarpetas") !=
                                        std::wstring::npos) {
                                    wildcard_search_started = invoke(item.Get());
                                    break;
                                }
                            }
                        }
                        Sleep(800);
                        for (const wchar_t character : std::wstring(L"*.txt")) {
                            PostMessageW(app_window, WM_CHAR, character, 0);
                            Sleep(40);
                        }
                        bool wildcard_found = false;
                        bool wildcard_included_binary = false;
                        const bool wildcard_search = wait_for_app(
                            [&] {
                                ComPtr<IUIAutomationElement> window_now =
                                    find_window(automation.Get(), process.id());
                                ComPtr<IUIAutomationElement> results =
                                    window_now != nullptr
                                        ? find_by_id(automation.Get(), window_now.Get(),
                                                     L"pane.primary.list")
                                        : nullptr;
                                if (results == nullptr) {
                                    return false;
                                }
                                wildcard_found = false;
                                wildcard_included_binary = false;
                                for (const ComPtr<IUIAutomationElement>& row :
                                     children(automation.Get(), results.Get())) {
                                    const std::wstring name =
                                        read_string(row.Get(), UIA_NamePropertyId);
                                    wildcard_found =
                                        wildcard_found || same_text(name, L"alpha.txt");
                                    wildcard_included_binary =
                                        wildcard_included_binary ||
                                        same_text(name, L"pixel.bmp");
                                }
                                return wildcard_found && !wildcard_included_binary;
                            },
                            kActionTimeoutMs, process);
                        std::printf("[ %s ] a wildcard search matches text files\n",
                                    wildcard_search && !wildcard_included_binary
                                        ? "PASS"
                                        : "FAIL");
                        check(wildcard_search && !wildcard_included_binary,
                              "*.txt keeps text files and excludes other names");
                        PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                        PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                        wait_for_app(
                            [&] {
                                ComPtr<IUIAutomationElement> window_now =
                                    find_window(automation.Get(), process.id());
                                ComPtr<IUIAutomationElement> results =
                                    window_now != nullptr
                                        ? find_by_id(automation.Get(), window_now.Get(),
                                                     L"pane.primary.list")
                                        : nullptr;
                                return results != nullptr &&
                                       contains_name(children(automation.Get(), results.Get()),
                                                     L"pixel.bmp");
                            },
                            kActionTimeoutMs, process);
                    }
                }
            }
        }

        // Content search matches file bodies. Quick Look reports the first
        // matching line and scrolls to it, so a long file need not be read by
        // hand to see why it matched.
        {
            const auto open_folder_menu = [&]() {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                ComPtr<IUIAutomationElement> menu;
                if (current == nullptr) {
                    return menu;
                }
                ComPtr<IUIAutomationElement> list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                if (list == nullptr) {
                    return menu;
                }
                const RECT bounds = read_rect(list.Get());
                POINT point{ (bounds.left + bounds.right) / 2, bounds.bottom - 24 };
                ScreenToClient(app_window, &point);
                const LPARAM position = MAKELPARAM(point.x, point.y);
                PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, position);
                PostMessageW(app_window, WM_RBUTTONUP, 0, position);
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        if (window_now == nullptr) {
                            return false;
                        }
                        menu = find_by_id(automation.Get(), window_now.Get(), L"menu");
                        return menu != nullptr;
                    },
                    kActionTimeoutMs, process);
                return menu;
            };
            const auto find_content_toggle = [&](IUIAutomationElement* menu) {
                ComPtr<IUIAutomationElement> found;
                if (menu == nullptr) {
                    return found;
                }
                for (const ComPtr<IUIAutomationElement>& item :
                     children(automation.Get(), menu)) {
                    const std::wstring name = read_string(item.Get(), UIA_NamePropertyId);
                    if (name.find(L"Search file contents") != std::wstring::npos ||
                        name.find(L"Buscar en el contenido") != std::wstring::npos) {
                        found = item;
                        break;
                    }
                }
                return found;
            };
            const auto content_state = [&](IUIAutomationElement* element) {
                ComPtr<IUnknown> unknown;
                ComPtr<IUIAutomationTogglePattern> pattern;
                if (element == nullptr ||
                    FAILED(element->GetCurrentPattern(UIA_TogglePatternId, &unknown)) ||
                    unknown == nullptr) {
                    return ToggleState_Indeterminate;
                }
                unknown.As(&pattern);
                ToggleState state = ToggleState_Indeterminate;
                if (pattern == nullptr ||
                    FAILED(pattern->get_CurrentToggleState(&state))) {
                    return ToggleState_Indeterminate;
                }
                return state;
            };

            ComPtr<IUIAutomationElement> menu = open_folder_menu();
            ComPtr<IUIAutomationElement> content_toggle = find_content_toggle(menu.Get());
            const ToggleState initial_content_state = content_state(content_toggle.Get());
            bool content_changed = false;
            if (content_toggle != nullptr && initial_content_state == ToggleState_Off) {
                ComPtr<IUnknown> unknown;
                ComPtr<IUIAutomationTogglePattern> pattern;
                if (SUCCEEDED(content_toggle->GetCurrentPattern(UIA_TogglePatternId, &unknown)) &&
                    unknown != nullptr) {
                    unknown.As(&pattern);
                }
                content_changed =
                    pattern != nullptr && SUCCEEDED(pattern->Toggle());
            }
            std::printf("[ %s ] the folder menu exposes content search\n",
                        content_toggle != nullptr ? "PASS" : "FAIL");
            check(content_toggle != nullptr,
                  "the folder menu offers a content-search toggle");
            check(initial_content_state != ToggleState_Indeterminate,
                  "the content-search toggle reports its state");
            PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
            PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
            wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> window_now =
                        find_window(automation.Get(), process.id());
                    return window_now != nullptr &&
                           find_by_id(automation.Get(), window_now.Get(), L"menu") == nullptr;
                },
                kActionTimeoutMs, process);

            menu = open_folder_menu();
            bool content_search_started = false;
            if (menu != nullptr) {
                for (const ComPtr<IUIAutomationElement>& item :
                     children(automation.Get(), menu.Get())) {
                    const std::wstring name = read_string(item.Get(), UIA_NamePropertyId);
                    if (name.find(L"Search subfolders") != std::wstring::npos ||
                        name.find(L"Buscar en las subcarpetas") != std::wstring::npos) {
                        content_search_started = invoke(item.Get());
                        break;
                    }
                }
            }
            std::printf("[ %s ] content search can start from the folder menu\n",
                        content_search_started ? "PASS" : "FAIL");
            check(content_search_started, "the content search action can be invoked");

            bool content_result = false;
            if (content_search_started) {
                Sleep(800);
                for (const wchar_t character : std::wstring(L"underground")) {
                    PostMessageW(app_window, WM_CHAR, character, 0);
                    Sleep(40);
                }
                bool notes_listed = false;
                const bool content_found = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        if (window_now == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> results =
                            find_by_id(automation.Get(), window_now.Get(),
                                       L"pane.primary.list");
                        if (results == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), results.Get())) {
                            if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                          L"Folder\\notes.txt")) {
                                notes_listed = true;
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] search finds a file by its content\n",
                            content_found && notes_listed ? "PASS" : "FAIL");
                check(content_found && notes_listed,
                      "content search returns the file whose body matches");

                ComPtr<IUIAutomationElement> notes_row;
                ComPtr<IUIAutomationElement> results_list;
                {
                    ComPtr<IUIAutomationElement> window_now =
                        find_window(automation.Get(), process.id());
                    results_list =
                        window_now != nullptr
                            ? find_by_id(automation.Get(), window_now.Get(),
                                         L"pane.primary.list")
                            : nullptr;
                    if (results_list != nullptr) {
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), results_list.Get())) {
                            if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                          L"Folder\\notes.txt")) {
                                notes_row = row;
                                break;
                            }
                        }
                    }
                }
                bool quicklook_opened = false;
                if (notes_row != nullptr) {
                    const RECT row_rect = read_rect(notes_row.Get());
                    POINT row_point{ (row_rect.left + row_rect.right) / 2,
                                     (row_rect.top + row_rect.bottom) / 2 };
                    ScreenToClient(app_window, &row_point);
                    const LPARAM row_position = MAKELPARAM(row_point.x, row_point.y);
                    PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, row_position);
                    PostMessageW(app_window, WM_RBUTTONUP, 0, row_position);
                    ComPtr<IUIAutomationElement> entry_menu;
                    const bool entry_menu_opened = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            if (window_now == nullptr) {
                                return false;
                            }
                            entry_menu =
                                find_by_id(automation.Get(), window_now.Get(), L"menu");
                            return entry_menu != nullptr;
                        },
                        kActionTimeoutMs, process);
                    if (entry_menu_opened) {
                        for (const ComPtr<IUIAutomationElement>& item :
                             children(automation.Get(), entry_menu.Get())) {
                            const std::wstring name =
                                read_string(item.Get(), UIA_NamePropertyId);
                            if (name == L"Quick Look" ||
                                name == L"Vista r\u00E1pida") {
                                quicklook_opened = invoke(item.Get());
                                break;
                            }
                        }
                    }
                }
                std::printf("[ %s ] the content result opens Quick Look from its menu\n",
                            quicklook_opened ? "PASS" : "FAIL");
                check(quicklook_opened,
                      "the content-search result exposes Quick Look in its menu");
                if (quicklook_opened) {
                    std::wstring preview_help;
                    const bool match_reported = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            if (window_now == nullptr) {
                                return false;
                            }
                            ComPtr<IUIAutomationElement> preview = find_by_id(
                                automation.Get(), window_now.Get(), L"quicklook");
                            if (preview == nullptr) {
                                return false;
                            }
                            preview_help =
                                read_string(preview.Get(), UIA_HelpTextPropertyId);
                            return preview_help.find(L"line 12") != std::wstring::npos ||
                                   preview_help.find(L"l\u00EDnea 12") != std::wstring::npos;
                        },
                        kActionTimeoutMs, process);
                    std::printf("[ %s ] Quick Look reveals the matching line\n",
                                match_reported ? "PASS" : "FAIL");
                    check(match_reported,
                          "the content-search preview reports the matching line number");
                    PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                    wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> window_now =
                                find_window(automation.Get(), process.id());
                            return window_now != nullptr &&
                                   find_by_id(automation.Get(), window_now.Get(),
                                              L"quicklook") == nullptr;
                        },
                        kActionTimeoutMs, process);
                }
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                std::printf("[ %s ] content search exits with Escape\n",
                            content_found ? "PASS" : "FAIL");
                content_result = content_found;
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> list =
                            window_now != nullptr
                                ? find_by_id(automation.Get(), window_now.Get(),
                                             L"pane.primary.list")
                                : nullptr;
                        if (list == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), list.Get())) {
                            if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                          L"alpha.txt")) {
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
            }
            check(content_result, "content search completes for the fixture folder");

            if (content_changed) {
                menu = open_folder_menu();
                content_toggle = find_content_toggle(menu.Get());
                const ToggleState state = content_state(content_toggle.Get());
                if (state == ToggleState_On) {
                    ComPtr<IUnknown> unknown;
                    ComPtr<IUIAutomationTogglePattern> pattern;
                    if (content_toggle != nullptr &&
                        SUCCEEDED(
                            content_toggle->GetCurrentPattern(UIA_TogglePatternId, &unknown)) &&
                        unknown != nullptr) {
                        unknown.As(&pattern);
                        if (pattern != nullptr) {
                            pattern->Toggle();
                        }
                    }
                }
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        return window_now != nullptr &&
                               find_by_id(automation.Get(), window_now.Get(), L"menu") ==
                                   nullptr;
                    },
                    kActionTimeoutMs, process);
            }
        }

        // Images zoom with the wheel and pan with the mouse. UI Automation
        // reports the magnification so the preview is usable without sight.
        {
            ComPtr<IUIAutomationElement> window_now =
                find_window(automation.Get(), process.id());
            ComPtr<IUIAutomationElement> image_list =
                window_now != nullptr
                    ? find_by_id(automation.Get(), window_now.Get(), L"pane.primary.list")
                    : nullptr;
            ComPtr<IUIAutomationElement> image_row;
            if (image_list != nullptr) {
                for (const ComPtr<IUIAutomationElement>& row :
                     children(automation.Get(), image_list.Get())) {
                    if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                  L"pixel.bmp")) {
                        image_row = row;
                        break;
                    }
                }
            }
            bool image_preview_opened = false;
            if (image_row != nullptr) {
                const RECT row_rect = read_rect(image_row.Get());
                POINT row_point{ (row_rect.left + row_rect.right) / 2,
                                 (row_rect.top + row_rect.bottom) / 2 };
                ScreenToClient(app_window, &row_point);
                const LPARAM row_position = MAKELPARAM(row_point.x, row_point.y);
                PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, row_position);
                PostMessageW(app_window, WM_RBUTTONUP, 0, row_position);
                ComPtr<IUIAutomationElement> entry_menu;
                if (wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            if (current == nullptr) {
                                return false;
                            }
                            entry_menu =
                                find_by_id(automation.Get(), current.Get(), L"menu");
                            return entry_menu != nullptr;
                        },
                        kActionTimeoutMs, process)) {
                    for (const ComPtr<IUIAutomationElement>& item :
                         children(automation.Get(), entry_menu.Get())) {
                        const std::wstring name =
                            read_string(item.Get(), UIA_NamePropertyId);
                        if (name == L"Quick Look" || name == L"Vista r\u00E1pida") {
                            image_preview_opened = invoke(item.Get());
                            break;
                        }
                    }
                }
            }
            std::printf("[ %s ] the image preview opens from the file menu\n",
                        image_preview_opened ? "PASS" : "FAIL");
            check(image_preview_opened, "the image exposes Quick Look in its menu");

            if (image_preview_opened) {
                ComPtr<IUIAutomationElement> preview;
                std::wstring preview_help;
                const bool image_ready = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        preview = find_by_id(automation.Get(), current.Get(), L"quicklook");
                        if (preview == nullptr) {
                            return false;
                        }
                        preview_help = read_string(preview.Get(), UIA_HelpTextPropertyId);
                        return preview_help.find(L"8 \u00D7 8") != std::wstring::npos;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] the image preview reports its dimensions\n",
                            image_ready ? "PASS" : "FAIL");
                check(image_ready, "the image preview publishes its pixel dimensions");

                bool zoomed = false;
                if (image_ready) {
                    const RECT preview_rect = read_rect(preview.Get());
                    const POINT screen_center{
                        (preview_rect.left + preview_rect.right) / 2,
                        (preview_rect.top + preview_rect.bottom) / 2
                    };
                    PostMessageW(app_window, WM_MOUSEWHEEL,
                                 MAKEWPARAM(0, WHEEL_DELTA),
                                 MAKELPARAM(screen_center.x, screen_center.y));
                    zoomed = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            ComPtr<IUIAutomationElement> current_preview =
                                current != nullptr
                                    ? find_by_id(automation.Get(), current.Get(),
                                                 L"quicklook")
                                    : nullptr;
                            if (current_preview == nullptr) {
                                return false;
                            }
                            const std::wstring help =
                                read_string(current_preview.Get(),
                                            UIA_HelpTextPropertyId);
                            return help.find(L"115%") != std::wstring::npos;
                        },
                        kActionTimeoutMs, process);
                }
                std::printf("[ %s ] the wheel zooms the image\n",
                            zoomed ? "PASS" : "FAIL");
                check(zoomed, "the image preview reports the zoomed magnification");

                bool reset = false;
                if (zoomed) {
                    const RECT preview_rect = read_rect(preview.Get());
                    POINT client_point{ (preview_rect.left + preview_rect.right) / 2,
                                        (preview_rect.top + preview_rect.bottom) / 2 };
                    ScreenToClient(app_window, &client_point);
                    PostMessageW(app_window, WM_LBUTTONDBLCLK, MK_LBUTTON,
                                 MAKELPARAM(client_point.x, client_point.y));
                    reset = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            ComPtr<IUIAutomationElement> current_preview =
                                current != nullptr
                                    ? find_by_id(automation.Get(), current.Get(),
                                                 L"quicklook")
                                    : nullptr;
                            if (current_preview == nullptr) {
                                return false;
                            }
                            const std::wstring help =
                                read_string(current_preview.Get(),
                                            UIA_HelpTextPropertyId);
                            return help.find(L"115%") == std::wstring::npos;
                        },
                        kActionTimeoutMs, process);
                }
                std::printf("[ %s ] double-click returns the image to fit\n",
                            reset ? "PASS" : "FAIL");
                check(reset, "the image preview resets its magnification");

                PostMessageW(app_window, WM_KEYDOWN, VK_OEM_PLUS, 0);
                PostMessageW(app_window, WM_KEYUP, VK_OEM_PLUS, 0);
                const bool key_zoomed = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> current_preview =
                            current != nullptr
                                ? find_by_id(automation.Get(), current.Get(), L"quicklook")
                                : nullptr;
                        return current_preview != nullptr &&
                               read_string(current_preview.Get(),
                                           UIA_HelpTextPropertyId)
                                       .find(L"115%") != std::wstring::npos;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] the keyboard zooms the image\n",
                            key_zoomed ? "PASS" : "FAIL");
                check(key_zoomed, "the plus key raises the reported magnification");

                // While zoomed the arrow keys pan instead of closing the card.
                PostMessageW(app_window, WM_KEYDOWN, VK_RIGHT, 0);
                PostMessageW(app_window, WM_KEYUP, VK_RIGHT, 0);
                PostMessageW(app_window, WM_KEYDOWN, VK_DOWN, 0);
                PostMessageW(app_window, WM_KEYUP, VK_DOWN, 0);
                PostMessageW(app_window, WM_KEYDOWN, '0', 0);
                PostMessageW(app_window, WM_KEYUP, '0', 0);
                const bool key_reset = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> current_preview =
                            current != nullptr
                                ? find_by_id(automation.Get(), current.Get(), L"quicklook")
                                : nullptr;
                        return current_preview != nullptr &&
                               read_string(current_preview.Get(),
                                           UIA_HelpTextPropertyId)
                                       .find(L"115%") == std::wstring::npos;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] zoomed arrow keys pan without closing the card\n",
                            key_reset ? "PASS" : "FAIL");
                check(key_reset, "the arrows pan the zoomed image and keep the preview");
                std::printf("[ %s ] zero returns the image to fit\n",
                            key_reset ? "PASS" : "FAIL");
                check(key_reset, "the zero key resets the image magnification");

                // At fit the arrows are ordinary list commands again, so the
                // card closes before the key can act on the list underneath.
                PostMessageW(app_window, WM_KEYDOWN, VK_RIGHT, 0);
                PostMessageW(app_window, WM_KEYUP, VK_RIGHT, 0);
                const bool fit_arrow_closed = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        return current != nullptr &&
                               find_by_id(automation.Get(), current.Get(), L"quicklook") ==
                                   nullptr;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] an arrow at fit dismisses the preview\n",
                            fit_arrow_closed ? "PASS" : "FAIL");
                check(fit_arrow_closed,
                      "the preview closes before an unhandled arrow reaches the list");
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        return current != nullptr &&
                               find_by_id(automation.Get(), current.Get(), L"quicklook") ==
                                   nullptr;
                    },
                    kActionTimeoutMs, process);
            }
        }

        // A ZIP preview summarizes its real contents on the worker thread
        // instead of showing only the shell's archive icon.
        {
            ComPtr<IUIAutomationElement> current =
                find_window(automation.Get(), process.id());
            ComPtr<IUIAutomationElement> zip_list =
                current != nullptr
                    ? find_by_id(automation.Get(), current.Get(), L"pane.primary.list")
                    : nullptr;
            ComPtr<IUIAutomationElement> zip_row;
            if (zip_list != nullptr) {
                for (const ComPtr<IUIAutomationElement>& row :
                     children(automation.Get(), zip_list.Get())) {
                    if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                  L"fixture.zip")) {
                        zip_row = row;
                        break;
                    }
                }
            }
            check(zip_row != nullptr && select(zip_row.Get()),
                  "fixture.zip accepts a selection for its archive preview");
            if (zip_row != nullptr) {
                PostMessageW(app_window, WM_KEYDOWN, VK_SPACE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_SPACE, 0);
                const bool archive_summary = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        ComPtr<IUIAutomationElement> preview =
                            window_now != nullptr
                                ? find_by_id(automation.Get(), window_now.Get(), L"quicklook")
                                : nullptr;
                        if (preview == nullptr ||
                            !same_text(read_string(preview.Get(), UIA_NamePropertyId),
                                       L"fixture.zip")) {
                            return false;
                        }
                        const std::wstring help =
                            read_string(preview.Get(), UIA_HelpTextPropertyId);
                        const bool has_file =
                            help.find(L"1 file") != std::wstring::npos ||
                            help.find(L"1 archivo") != std::wstring::npos;
                        const bool uncompressed =
                            help.find(L"uncompressed") != std::wstring::npos ||
                            help.find(L"sin comprimir") != std::wstring::npos;
                        return has_file && uncompressed;
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] a ZIP preview summarizes its contents\n",
                            archive_summary ? "PASS" : "FAIL");
                check(archive_summary,
                      "the archive preview reports its files and uncompressed size");
                PostMessageW(app_window, WM_KEYDOWN, VK_ESCAPE, 0);
                PostMessageW(app_window, WM_KEYUP, VK_ESCAPE, 0);
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> window_now =
                            find_window(automation.Get(), process.id());
                        return window_now != nullptr &&
                               find_by_id(automation.Get(), window_now.Get(), L"quicklook") ==
                                   nullptr;
                    },
                    kActionTimeoutMs, process);
            }
        }

        // Split view: the toolbar button exposes both panes, F6 moves the
        // keyboard focus between them, and the same button closes the second
        // pane again. None of this changes the open folders.
        ComPtr<IUIAutomationElement> split_button =
            find_by_id(automation.Get(), window.Get(), L"toolbar.split");
        check(invoke(split_button.Get()), "the split view button accepts an invoke request");

        ComPtr<IUIAutomationElement> primary_list;
        ComPtr<IUIAutomationElement> secondary_list;
        RECT primary_rect{};
        RECT secondary_rect{};
        const bool split_opened = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                primary_list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                secondary_list =
                    find_by_id(automation.Get(), current.Get(), L"pane.secondary.list");
                if (primary_list == nullptr || secondary_list == nullptr) {
                    return false;
                }
                primary_rect = read_rect(primary_list.Get());
                secondary_rect = read_rect(secondary_list.Get());
                return primary_rect.right > primary_rect.left &&
                       secondary_rect.right > secondary_rect.left &&
                       secondary_rect.left >= primary_rect.right - 4;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] split view exposes two side-by-side lists\n",
                    split_opened ? "PASS" : "FAIL");
        check(split_opened, "both panes are exposed side by side after enabling split view");

        if (split_opened) {
            invoke(primary_list.Get());
            bool primary_focused = false;
            const bool primary_focus_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> list =
                        find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                    primary_focused = keyboard_focused(list.Get()) ||
                                      any_child_focused(automation.Get(), list.Get());
                    return primary_focused;
                },
                kActionTimeoutMs, process);
            check(primary_focus_ready, "the primary list reports focus before F6");

            PostMessageW(app_window, WM_KEYDOWN, VK_F6, 0);
            PostMessageW(app_window, WM_KEYUP, VK_F6, 0);
            bool secondary_focused = false;
            const bool secondary_focus_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> list =
                        find_by_id(automation.Get(), current.Get(), L"pane.secondary.list");
                    secondary_focused = keyboard_focused(list.Get()) ||
                                        any_child_focused(automation.Get(), list.Get());
                    return secondary_focused;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] F6 moves focus to the secondary pane\n",
                        secondary_focus_ready ? "PASS" : "FAIL");
            check(secondary_focus_ready, "the secondary pane receives keyboard focus");

            PostMessageW(app_window, WM_KEYDOWN, VK_F6, 0);
            PostMessageW(app_window, WM_KEYUP, VK_F6, 0);
            bool primary_back = false;
            const bool primary_back_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> list =
                        find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                    primary_back = keyboard_focused(list.Get()) ||
                                   any_child_focused(automation.Get(), list.Get());
                    return primary_back;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] F6 returns focus to the primary pane\n",
                        primary_back_ready ? "PASS" : "FAIL");
            check(primary_back_ready, "the primary pane receives focus again");

            // The window has one shared sort order, so sorting from one pane
            // must reorder both and keep the header checkmarks meaningful.
            const auto list_names = [&](IUIAutomationElement* list_element) {
                std::vector<std::wstring> names;
                for (const ComPtr<IUIAutomationElement>& row :
                     children(automation.Get(), list_element)) {
                    names.push_back(read_string(row.Get(), UIA_NamePropertyId));
                }
                return names;
            };
            std::vector<std::wstring> name_order;
            const bool rows_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> secondary =
                        find_by_id(automation.Get(), current.Get(), L"pane.secondary.list");
                    if (secondary == nullptr) {
                        return false;
                    }
                    name_order = list_names(secondary.Get());
                    return name_order.size() >= 3;
                },
                kActionTimeoutMs, process);
            check(rows_ready, "both split panes list the same folder rows");

            ComPtr<IUIAutomationElement> size_header =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.column.2");
            check(size_header != nullptr && invoke(size_header.Get()),
                  "the Size header accepts a sort request in split view");
            const bool shared_sort = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> primary =
                        find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                    ComPtr<IUIAutomationElement> secondary =
                        find_by_id(automation.Get(), current.Get(), L"pane.secondary.list");
                    if (primary == nullptr || secondary == nullptr ||
                        name_order.size() < 3) {
                        return false;
                    }
                    const std::vector<std::wstring> primary_names =
                        list_names(primary.Get());
                    const std::vector<std::wstring> secondary_names =
                        list_names(secondary.Get());
                    return primary_names == secondary_names &&
                           secondary_names != name_order;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] sorting one pane reorders both panes\n",
                        shared_sort ? "PASS" : "FAIL");
            check(shared_sort, "the shared sort applies to both split panes");

            ComPtr<IUIAutomationElement> name_header =
                find_by_id(automation.Get(), window.Get(), L"pane.primary.column.0");
            if (shared_sort && name_header != nullptr) {
                invoke(name_header.Get());
                const bool order_restored = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> primary =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                        ComPtr<IUIAutomationElement> secondary =
                            find_by_id(automation.Get(), current.Get(),
                                       L"pane.secondary.list");
                        if (primary == nullptr || secondary == nullptr) {
                            return false;
                        }
                        const std::vector<std::wstring> primary_names =
                            list_names(primary.Get());
                        const std::vector<std::wstring> secondary_names =
                            list_names(secondary.Get());
                        if (primary_names != secondary_names) {
                            return false;
                        }
                        const auto alpha =
                            std::find(secondary_names.begin(), secondary_names.end(),
                                      L"alpha.txt");
                        const auto beta =
                            std::find(secondary_names.begin(), secondary_names.end(),
                                      L"beta.txt");
                        return alpha != secondary_names.end() &&
                               beta != secondary_names.end() && alpha < beta;
                    },
                    kActionTimeoutMs, process);
                check(order_restored, "the name order is restored for later steps");
            }

            split_button = find_by_id(automation.Get(), window.Get(), L"toolbar.split");
            check(invoke(split_button.Get()),
                  "the split view button closes the secondary pane");
            const bool split_closed = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(),
                                      L"pane.secondary.list") == nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] split view closes from the toolbar button\n",
                        split_closed ? "PASS" : "FAIL");
            check(split_closed, "the secondary pane disappears when split view closes");
        }

        // The status line is a polite live region. Toggling split view posts a
        // status message, so a registered client must receive its
        // LiveRegionChanged event and read the new text from the element.
        {
            ComPtr<IUIAutomationElement> current =
                find_window(automation.Get(), process.id());
            ComPtr<IUIAutomationElement> status =
                current != nullptr
                    ? find_by_id(automation.Get(), current.Get(), L"status")
                    : nullptr;
            const int live_setting = read_int(status.Get(), UIA_LiveSettingPropertyId);
            std::printf("[ %s ] the status line is a polite live region\n",
                        live_setting == static_cast<int>(LiveSetting::Polite) ? "PASS"
                                                                             : "FAIL");
            check(status != nullptr, "the status line is exposed");
            check(live_setting == static_cast<int>(LiveSetting::Polite),
                  "the status line publishes a polite live setting");

            ComPtr<LiveRegionHandler> live_handler;
            live_handler.Attach(new LiveRegionHandler());
            const HRESULT listening =
                current != nullptr
                    ? automation->AddAutomationEventHandler(
                          UIA_LiveRegionChangedEventId, current.Get(),
                          TreeScope_Subtree, nullptr, live_handler.Get())
                    : E_FAIL;
            check(SUCCEEDED(listening),
                  "a client can listen for live-region changes");

            ComPtr<IUIAutomationElement> split =
                find_by_id(automation.Get(), window.Get(), L"toolbar.split");
            check(invoke(split.Get()),
                  "split view can be toggled for the announcement test");
            const bool announced = wait_for_app(
                [&] {
                    if (!live_handler->fired()) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> window_now =
                        find_window(automation.Get(), process.id());
                    ComPtr<IUIAutomationElement> status_now =
                        window_now != nullptr
                            ? find_by_id(automation.Get(), window_now.Get(), L"status")
                            : nullptr;
                    const std::wstring text =
                        read_string(status_now.Get(), UIA_NamePropertyId);
                    return text.starts_with(L"Split view on") ||
                           text.starts_with(L"Vista dividida activada");
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] an action status update raises a live-region event\n",
                        announced ? "PASS" : "FAIL");
            check(announced, "assistive technology is notified of the status change");

            split = find_by_id(automation.Get(), window.Get(), L"toolbar.split");
            check(invoke(split.Get()), "split view closes after the announcement test");
            const bool closed_again = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> window_now =
                        find_window(automation.Get(), process.id());
                    return window_now != nullptr &&
                           find_by_id(automation.Get(), window_now.Get(),
                                      L"pane.secondary.list") == nullptr;
                },
                kActionTimeoutMs, process);
            check(closed_again, "the secondary pane is closed again");
            if (SUCCEEDED(listening) && current != nullptr) {
                automation->RemoveAutomationEventHandler(
                    UIA_LiveRegionChangedEventId, current.Get(), live_handler.Get());
            }
        }

        // Long paths collapse the middle breadcrumbs behind an ellipsis. Its
        // accessible button lists those segments and navigates to any of them.
        RECT original_window{};
        GetWindowRect(app_window, &original_window);
        WINDOWPLACEMENT original_placement{sizeof(WINDOWPLACEMENT)};
        const bool placement_known = GetWindowPlacement(app_window, &original_placement) != FALSE;
        if ((placement_known && original_placement.showCmd == SW_SHOWMAXIMIZED) ||
            IsZoomed(app_window)) {
            ShowWindow(app_window, SW_RESTORE);
        }
        const UINT window_dpi = GetDpiForWindow(app_window);
        const int minimum_width = MulDiv(960, static_cast<int>(window_dpi == 0 ? 96 : window_dpi), 96);
        const int minimum_height = MulDiv(620, static_cast<int>(window_dpi == 0 ? 96 : window_dpi), 96);
        SetWindowPos(app_window, nullptr, 0, 0, minimum_width, minimum_height,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

        // With more tabs than fit, the new-tab button stays pinned and visible
        // scroll arrows appear. Both are real, focusable UI Automation buttons.
        bool many_tabs = true;
        for (int index = 3; index <= 6 && many_tabs; ++index) {
            ComPtr<IUIAutomationElement> current =
                find_window(automation.Get(), process.id());
            ComPtr<IUIAutomationElement> new_tab_button =
                current != nullptr
                    ? find_by_id(automation.Get(), current.Get(), L"tab.new")
                    : nullptr;
            if (!invoke(new_tab_button.Get())) {
                many_tabs = false;
                break;
            }
            const std::wstring created_id = L"tab." + std::to_wstring(index);
            many_tabs = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> window_now =
                        find_window(automation.Get(), process.id());
                    return window_now != nullptr &&
                           find_by_id(automation.Get(), window_now.Get(),
                                      created_id.c_str()) != nullptr;
                },
                kActionTimeoutMs, process);
        }
        std::printf("[ %s ] extra tabs overflow the strip\n", many_tabs ? "PASS" : "FAIL");
        check(many_tabs, "seven tabs are created for the overflow test");

        ComPtr<IUIAutomationElement> tabs_node =
            find_by_id(automation.Get(), window.Get(), L"tabs");
        ComPtr<IUIAutomationElement> pinned_new_tab =
            find_by_id(automation.Get(), window.Get(), L"tab.new");
        const RECT tabs_rect = read_rect(tabs_node.Get());
        const RECT pinned_rect = read_rect(pinned_new_tab.Get());
        const bool new_tab_pinned =
            tabs_node != nullptr && pinned_new_tab != nullptr &&
            pinned_rect.left >= tabs_rect.left && pinned_rect.right <= tabs_rect.right &&
            pinned_rect.top >= tabs_rect.top && pinned_rect.bottom <= tabs_rect.bottom;
        std::printf("[ %s ] the new tab button stays inside the strip\n",
                    new_tab_pinned ? "PASS" : "FAIL");
        check(new_tab_pinned, "the new tab button remains pinned when tabs overflow");

        ComPtr<IUIAutomationElement> scroll_left;
        const bool left_ready = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                scroll_left =
                    find_by_id(automation.Get(), current.Get(), L"tab.scroll-left");
                return scroll_left != nullptr;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] overflowing tabs expose a scroll button\n",
                    left_ready ? "PASS" : "FAIL");
        check(left_ready, "an overflowing tab strip exposes its scroll button");

        if (left_ready) {
            check(invoke(scroll_left.Get()), "the tab scroll button accepts an invoke request");
            const bool right_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    return current != nullptr &&
                           find_by_id(automation.Get(), current.Get(),
                                      L"tab.scroll-right") != nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] scrolling back exposes the opposite button\n",
                        right_ready ? "PASS" : "FAIL");
            check(right_ready, "scrolled tabs expose the reverse scroll button");
        }

        const std::wstring deep_folder = folder + L"\\Folder\\Level one\\Level two";
        ComPtr<IUIAutomationElement> path_node =
            find_by_id(automation.Get(), window.Get(), L"toolbar.path");
        check(path_node != nullptr && SUCCEEDED(path_node->SetFocus()),
              "the address bar accepts focus through UI Automation");
        const bool path_editing = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> path =
                    find_by_id(automation.Get(), current.Get(), L"toolbar.path");
                return path != nullptr && keyboard_focused(path.Get());
            },
            kActionTimeoutMs, process);
        check(path_editing, "focus opens the address editor");

        ComPtr<IUIAutomationElement> focused_path =
            find_by_id(automation.Get(), window.Get(), L"toolbar.path");
        check(set_value(focused_path.Get(), deep_folder),
              "the address bar accepts a deep path through UI Automation");
        const bool editor_dismissed = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> path =
                    find_by_id(automation.Get(), current.Get(), L"toolbar.path");
                ComPtr<IUIAutomationElement> list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                return path != nullptr && !keyboard_focused(path.Get()) &&
                       list != nullptr &&
                       (keyboard_focused(list.Get()) ||
                        any_child_focused(automation.Get(), list.Get()));
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] setting the address returns focus to the list\n",
                    editor_dismissed ? "PASS" : "FAIL");
        check(editor_dismissed,
              "a navigated address closes the editor and focuses the list");

        ComPtr<IUIAutomationElement> overflow;
        const bool overflow_ready = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                overflow = find_by_id(automation.Get(), current.Get(), L"toolbar.crumbs");
                return overflow != nullptr;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] a long path exposes its hidden segments\n",
                    overflow_ready ? "PASS" : "FAIL");
        check(overflow_ready, "the collapsed breadcrumbs expose an accessible button");

        if (overflow_ready) {
            check(invoke(overflow.Get()), "the hidden segments button opens a menu");
            ComPtr<IUIAutomationElement> crumb_menu;
            const bool crumb_menu_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    crumb_menu = find_by_id(automation.Get(), current.Get(), L"menu");
                    return crumb_menu != nullptr;
                },
                kActionTimeoutMs, process);
            check(crumb_menu_ready, "the collapsed segments open a menu");

            ComPtr<IUIAutomationElement> segment;
            std::wstring segment_path;
            if (crumb_menu != nullptr) {
                std::vector<std::filesystem::path> ancestors;
                for (std::filesystem::path candidate(deep_folder); !candidate.empty();
                     candidate = candidate.parent_path()) {
                    ancestors.push_back(candidate);
                    if (candidate == candidate.root_path()) {
                        break;
                    }
                }
                for (const ComPtr<IUIAutomationElement>& item :
                     children(automation.Get(), crumb_menu.Get())) {
                    const std::wstring name = read_string(item.Get(), UIA_NamePropertyId);
                    for (const std::filesystem::path& ancestor : ancestors) {
                        if (same_text(ancestor.filename().wstring(), name)) {
                            segment = item;
                            segment_path = ancestor.wstring();
                        }
                    }
                }
            }
            check(segment != nullptr, "the menu lists a collapsed segment");
            if (segment != nullptr) {
                check(invoke(segment.Get()), "a collapsed segment can be invoked");
                const bool crumb_navigated = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> list =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                        return list != nullptr &&
                               same_text(read_string(list.Get(), UIA_NamePropertyId),
                                         segment_path);
                    },
                    kActionTimeoutMs, process);
                std::printf("[ %s ] a collapsed segment navigates to that folder\n",
                            crumb_navigated ? "PASS" : "FAIL");
                check(crumb_navigated, "choosing a hidden segment changes the folder");

                ComPtr<IUIAutomationElement> crumb_back =
                    find_by_id(automation.Get(), window.Get(), L"toolbar.back");
                invoke(crumb_back.Get());
                wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> list =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                        return list != nullptr &&
                               same_text(read_string(list.Get(), UIA_NamePropertyId), deep_folder);
                    },
                    kActionTimeoutMs, process);
            }
        }

        // The inline rename editor is exposed as an editable UI Automation
        // node, so assistive technology can read and replace the name.
        ComPtr<IUIAutomationElement> root_path =
            find_by_id(automation.Get(), window.Get(), L"toolbar.path");
        check(set_value(root_path.Get(), folder),
              "the address bar returns to the fixture root");

        ComPtr<IUIAutomationElement> alpha_row;
        const bool alpha_ready = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                if (list == nullptr) {
                    return false;
                }
                for (const ComPtr<IUIAutomationElement>& row :
                     children(automation.Get(), list.Get())) {
                    if (same_text(read_string(row.Get(), UIA_NamePropertyId), L"alpha.txt")) {
                        alpha_row = row;
                        return true;
                    }
                }
                return false;
            },
            kActionTimeoutMs, process);
        check(alpha_ready, "the fixture root exposes alpha.txt again");

        if (alpha_ready) {
            check(select(alpha_row.Get()), "the rename target accepts a selection request");
            PostMessageW(app_window, WM_KEYDOWN, VK_F2, 0);
            PostMessageW(app_window, WM_KEYUP, VK_F2, 0);

            ComPtr<IUIAutomationElement> rename_editor;
            const bool editor_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    rename_editor =
                        find_by_id(automation.Get(), current.Get(), L"rename.editor");
                    return rename_editor != nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] the inline rename editor is exposed\n",
                        editor_ready ? "PASS" : "FAIL");
            check(editor_ready, "F2 exposes an editable rename node");

            if (editor_ready) {
                check(set_value(rename_editor.Get(), L"renamed through automation.txt"),
                      "the rename editor accepts a new name");
                PostMessageW(app_window, WM_KEYDOWN, VK_RETURN, 0);
                PostMessageW(app_window, WM_KEYUP, VK_RETURN, 0);
                const std::filesystem::path expected =
                    std::filesystem::path(folder) / L"renamed through automation.txt";
                const bool renamed = wait_for_app(
                    [&] { return std::filesystem::exists(expected); }, kActionTimeoutMs,
                    process);
                std::printf("[ %s ] an accessible rename changes the file on disk\n",
                            renamed ? "PASS" : "FAIL");
                check(renamed, "committing the rename through UI Automation renames the file");
            }
        }

        // A rename that only changes letter case is a valid rename, so undo
        // must restore the previous spelling instead of claiming that the old
        // name already exists. The folder menu exposes the same history.
        {
            const auto find_row_exact =
                [&](const std::wstring& name) -> ComPtr<IUIAutomationElement> {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return {};
                }
                ComPtr<IUIAutomationElement> list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                if (list == nullptr) {
                    return {};
                }
                for (const ComPtr<IUIAutomationElement>& row :
                     children(automation.Get(), list.Get())) {
                    if (read_string(row.Get(), UIA_NamePropertyId) == name) {
                        return row;
                    }
                }
                return {};
            };

            ComPtr<IUIAutomationElement> beta_row;
            const bool beta_ready = wait_for_app(
                [&] {
                    beta_row = find_row_exact(L"beta.txt");
                    return beta_row != nullptr;
                },
                kActionTimeoutMs, process);
            check(beta_ready, "the fixture root exposes beta.txt for the case test");

            bool case_renamed = false;
            if (beta_ready) {
                check(select(beta_row.Get()),
                      "beta.txt accepts a selection for the case test");
                PostMessageW(app_window, WM_KEYDOWN, VK_F2, 0);
                PostMessageW(app_window, WM_KEYUP, VK_F2, 0);
                ComPtr<IUIAutomationElement> case_editor;
                const bool case_editor_ready = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        case_editor =
                            find_by_id(automation.Get(), current.Get(), L"rename.editor");
                        return case_editor != nullptr;
                    },
                    kActionTimeoutMs, process);
                check(case_editor_ready,
                      "F2 opens the rename editor for the case test");
                if (case_editor_ready) {
                    check(set_value(case_editor.Get(), L"BETA.TXT"),
                          "the rename editor accepts a case-only name");
                    PostMessageW(app_window, WM_KEYDOWN, VK_RETURN, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_RETURN, 0);
                    case_renamed = wait_for_app(
                        [&] { return find_row_exact(L"BETA.TXT") != nullptr; },
                        kActionTimeoutMs, process);
                }
            }
            std::printf("[ %s ] a case-only rename shows the new spelling\n",
                        case_renamed ? "PASS" : "FAIL");
            check(case_renamed, "renaming only the case updates the row");

            bool menu_opened = false;
            ComPtr<IUIAutomationElement> undo_item;
            ComPtr<IUIAutomationElement> redo_item;
            if (case_renamed) {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                ComPtr<IUIAutomationElement> list =
                    current != nullptr
                        ? find_by_id(automation.Get(), current.Get(), L"pane.primary.list")
                        : nullptr;
                if (list != nullptr) {
                    const RECT bounds = read_rect(list.Get());
                    POINT point{ (bounds.left + bounds.right) / 2, bounds.bottom - 24 };
                    ScreenToClient(app_window, &point);
                    const LPARAM position = MAKELPARAM(point.x, point.y);
                    PostMessageW(app_window, WM_RBUTTONDOWN, MK_RBUTTON, position);
                    PostMessageW(app_window, WM_RBUTTONUP, 0, position);
                    menu_opened = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> now =
                                find_window(automation.Get(), process.id());
                            if (now == nullptr) {
                                return false;
                            }
                            ComPtr<IUIAutomationElement> menu =
                                find_by_id(automation.Get(), now.Get(), L"menu");
                            if (menu == nullptr) {
                                return false;
                            }
                            for (const ComPtr<IUIAutomationElement>& item :
                                 children(automation.Get(), menu.Get())) {
                                const std::wstring name =
                                    read_string(item.Get(), UIA_NamePropertyId);
                                if (name == L"Undo rename" ||
                                    name == L"Deshacer cambio de nombre") {
                                    undo_item = item;
                                } else if (name == L"Redo rename" ||
                                           name == L"Rehacer cambio de nombre") {
                                    redo_item = item;
                                }
                            }
                            return undo_item != nullptr && redo_item != nullptr;
                        },
                        kActionTimeoutMs, process);
                }
            }
            std::printf("[ %s ] the folder menu offers Undo and Redo rename\n",
                        menu_opened ? "PASS" : "FAIL");
            check(menu_opened,
                  "the folder menu exposes the rename history after a rename");
            const bool undo_enabled =
                undo_item != nullptr &&
                read_bool(undo_item.Get(), UIA_IsEnabledPropertyId);
            const bool redo_disabled =
                redo_item != nullptr &&
                !read_bool(redo_item.Get(), UIA_IsEnabledPropertyId);
            check(undo_enabled, "Undo rename is enabled for the latest rename");
            check(redo_disabled, "Redo rename is disabled before anything is undone");

            const bool undo_invoked = undo_enabled && invoke(undo_item.Get());
            check(undo_invoked, "Undo rename accepts an invoke request");
            const bool undone = undo_invoked && wait_for_app(
                [&] {
                    return find_row_exact(L"beta.txt") != nullptr &&
                           find_row_exact(L"BETA.TXT") == nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] Undo rename restores a case-only rename\n",
                        undone ? "PASS" : "FAIL");
            check(undone, "the previous spelling returns after Undo rename");
        }

        // The same case-only rename must work for an entry inside a ZIP, where
        // the entry's own name must not be treated as an existing collision.
        {
            ComPtr<IUIAutomationElement> zip_row;
            const bool zip_ready = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> list =
                        find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                    if (list == nullptr) {
                        return false;
                    }
                    for (const ComPtr<IUIAutomationElement>& row :
                         children(automation.Get(), list.Get())) {
                        if (read_string(row.Get(), UIA_NamePropertyId) == L"fixture.zip") {
                            zip_row = row;
                            return true;
                        }
                    }
                    return false;
                },
                kActionTimeoutMs, process);
            check(zip_ready, "the fixture root exposes fixture.zip for the archive rename");

            bool archive_opened = false;
            if (zip_ready && select(zip_row.Get())) {
                PostMessageW(app_window, WM_KEYDOWN, VK_RETURN, 0);
                PostMessageW(app_window, WM_KEYUP, VK_RETURN, 0);
                archive_opened = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> list =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                        return list != nullptr &&
                               same_text(read_string(list.Get(), UIA_NamePropertyId),
                                         folder + L"\\fixture.zip");
                    },
                    kActionTimeoutMs, process);
            }
            std::printf("[ %s ] Enter opens the ZIP archive in place\n",
                        archive_opened ? "PASS" : "FAIL");
            check(archive_opened, "the fixture archive opens as a folder");

            ComPtr<IUIAutomationElement> note_row;
            bool note_ready = false;
            if (archive_opened) {
                note_ready = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> list =
                            find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                        if (list == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), list.Get())) {
                            if (read_string(row.Get(), UIA_NamePropertyId) == L"note.txt") {
                                note_row = row;
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
            }
            check(note_ready, "the archive exposes note.txt");

            bool note_renamed = false;
            if (note_ready) {
                check(select(note_row.Get()),
                      "note.txt accepts a selection inside the archive");
                PostMessageW(app_window, WM_KEYDOWN, VK_F2, 0);
                PostMessageW(app_window, WM_KEYUP, VK_F2, 0);
                ComPtr<IUIAutomationElement> archive_editor;
                const bool archive_editor_ready = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        archive_editor =
                            find_by_id(automation.Get(), current.Get(), L"rename.editor");
                        return archive_editor != nullptr;
                    },
                    kActionTimeoutMs, process);
                check(archive_editor_ready,
                      "F2 opens the rename editor inside the archive");
                if (archive_editor_ready) {
                    check(set_value(archive_editor.Get(), L"NOTE.TXT"),
                          "the archive rename editor accepts a case-only name");
                    PostMessageW(app_window, WM_KEYDOWN, VK_RETURN, 0);
                    PostMessageW(app_window, WM_KEYUP, VK_RETURN, 0);
                    note_renamed = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            if (current == nullptr) {
                                return false;
                            }
                            ComPtr<IUIAutomationElement> list =
                                find_by_id(automation.Get(), current.Get(),
                                           L"pane.primary.list");
                            if (list == nullptr) {
                                return false;
                            }
                            for (const ComPtr<IUIAutomationElement>& row :
                                 children(automation.Get(), list.Get())) {
                                if (read_string(row.Get(), UIA_NamePropertyId) ==
                                    L"NOTE.TXT") {
                                    return true;
                                }
                            }
                            return false;
                        },
                        kActionTimeoutMs, process);
                }
            }
            std::printf("[ %s ] a case-only rename works inside a ZIP\n",
                        note_renamed ? "PASS" : "FAIL");
            check(note_renamed, "the archive entry keeps the new spelling");

            ComPtr<IUIAutomationElement> archive_path =
                find_by_id(automation.Get(), window.Get(), L"toolbar.path");
            check(set_value(archive_path.Get(), folder),
                  "the address bar leaves the archive");
            const bool root_restored = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> list =
                        find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                    return list != nullptr &&
                           same_text(read_string(list.Get(), UIA_NamePropertyId), folder);
                },
                kActionTimeoutMs, process);
            check(root_restored, "the fixture root returns after the archive rename");
        }

        // Relative address input resolves against the current folder instead of
        // the process working directory.
        ComPtr<IUIAutomationElement> relative_path =
            find_by_id(automation.Get(), window.Get(), L"toolbar.path");
        check(set_value(relative_path.Get(), L"Folder"),
              "the address bar accepts a relative folder name");
        const bool relative_navigated = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                return list != nullptr &&
                       same_text(read_string(list.Get(), UIA_NamePropertyId),
                                 folder + L"\\Folder");
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] a relative path navigates from the current folder\n",
                    relative_navigated ? "PASS" : "FAIL");
        check(relative_navigated, "typing Folder opens the child of the current folder");

        ComPtr<IUIAutomationElement> parent_path =
            find_by_id(automation.Get(), window.Get(), L"toolbar.path");
        check(set_value(parent_path.Get(), L".."),
              "the address bar accepts a parent-relative path");
        const bool parent_navigated = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                if (current == nullptr) {
                    return false;
                }
                ComPtr<IUIAutomationElement> list =
                    find_by_id(automation.Get(), current.Get(), L"pane.primary.list");
                return list != nullptr &&
                       same_text(read_string(list.Get(), UIA_NamePropertyId), folder);
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] a parent-relative path returns to the parent\n",
                    parent_navigated ? "PASS" : "FAIL");
        check(parent_navigated, "typing .. returns to the parent of the current folder");

        SetWindowPos(app_window, nullptr, original_window.left, original_window.top,
                     original_window.right - original_window.left,
                     original_window.bottom - original_window.top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (placement_known && original_placement.showCmd == SW_SHOWMAXIMIZED) {
            ShowWindow(app_window, SW_SHOWMAXIMIZED);
        }
    }

    // Icon-only toolbar buttons and elided text reveal their full value in a
    // themed tooltip, which is also published to UI Automation.
    {
        ComPtr<IUIAutomationElement> current =
            find_window(automation.Get(), process.id());
        ComPtr<IUIAutomationElement> settings_button =
            current != nullptr
                ? find_by_id(automation.Get(), current.Get(), L"toolbar.settings")
                : nullptr;
        check(settings_button != nullptr, "the settings button is available for hover");
        if (settings_button != nullptr) {
            const HWND app_window = reinterpret_cast<HWND>(native_window);
            const RECT button_rect = read_rect(settings_button.Get());
            POINT hover_point{ (button_rect.left + button_rect.right) / 2,
                               (button_rect.top + button_rect.bottom) / 2 };
            // The tooltip is armed by real hover tracking, so put the pointer
            // over the button as well as posting the move for determinism.
            POINT previous_cursor{};
            GetCursorPos(&previous_cursor);
            // A background window can lose the hover to whatever covers it,
            // so raise it above other windows without activating it.
            SetWindowPos(app_window, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            SetCursorPos(hover_point.x, hover_point.y);
            ScreenToClient(app_window, &hover_point);
            const LPARAM hover = MAKELPARAM(hover_point.x, hover_point.y);
            PostMessageW(app_window, WM_MOUSEMOVE, 0, hover);

            ComPtr<IUIAutomationElement> tooltip;
            const bool tooltip_visible = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> window =
                        find_window(automation.Get(), process.id());
                    if (window == nullptr) {
                        return false;
                    }
                    tooltip = find_by_id(automation.Get(), window.Get(), L"tooltip");
                    return tooltip != nullptr &&
                           same_text(read_string(tooltip.Get(), UIA_NamePropertyId),
                                     read_string(settings_button.Get(), UIA_NamePropertyId));
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] hovering a toolbar button shows its name\n",
                        tooltip_visible ? "PASS" : "FAIL");
            check(tooltip_visible, "the hover tooltip names the settings button");

            PostMessageW(app_window, WM_MOUSELEAVE, 0, 0);
            const bool tooltip_hidden = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> window =
                        find_window(automation.Get(), process.id());
                    return window != nullptr &&
                           find_by_id(automation.Get(), window.Get(), L"tooltip") == nullptr;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] leaving the button hides the tooltip\n",
                        tooltip_hidden ? "PASS" : "FAIL");
            check(tooltip_hidden, "the tooltip disappears when the pointer leaves");
            SetCursorPos(previous_cursor.x, previous_cursor.y);
            SetWindowPos(app_window, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }

    // Middle-clicking a sidebar place opens it in a new tab, like its
    // context menu entry.
    if (native_window != nullptr) {
        ComPtr<IUIAutomationElement> place =
            find_by_id(automation.Get(), window.Get(), L"sidebar.0");
        ComPtr<IUIAutomationElement> tabs_group =
            find_by_id(automation.Get(), window.Get(), L"tabs");
        const std::size_t tab_count =
            tabs_group != nullptr ? children(automation.Get(), tabs_group.Get()).size() : 0;
        if (place != nullptr) {
            const HWND app_window = reinterpret_cast<HWND>(native_window);
            const RECT bounds = read_rect(place.Get());
            POINT point{ (bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2 };
            ScreenToClient(app_window, &point);
            const LPARAM position = MAKELPARAM(point.x, point.y);
            PostMessageW(app_window, WM_MBUTTONDOWN, MK_MBUTTON, position);
            PostMessageW(app_window, WM_MBUTTONUP, 0, position);
            const bool place_tab = wait_for_app(
                [&] {
                    ComPtr<IUIAutomationElement> current =
                        find_window(automation.Get(), process.id());
                    if (current == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> group =
                        find_by_id(automation.Get(), current.Get(), L"tabs");
                    return group != nullptr &&
                           children(automation.Get(), group.Get()).size() > tab_count;
                },
                kActionTimeoutMs, process);
            std::printf("[ %s ] middle-clicking a sidebar place opens a tab\n",
                        place_tab ? "PASS" : "FAIL");
            check(place_tab, "the sidebar place opens in a new tab");
        }
    }

    // The sidebar can be hidden to reclaim its space, and the settings menu
    // publishes that toggle like the other layout and visibility switches.
    if (native_window != nullptr) {
        const auto find_sidebar_toggle = [&]() -> ComPtr<IUIAutomationElement> {
            ComPtr<IUIAutomationElement> current =
                find_window(automation.Get(), process.id());
            if (current == nullptr) {
                return nullptr;
            }
            ComPtr<IUIAutomationElement> menu =
                find_by_id(automation.Get(), current.Get(), L"menu",
                           TreeScope_Descendants);
            if (menu == nullptr) {
                return nullptr;
            }
            for (const ComPtr<IUIAutomationElement>& child :
                 children(automation.Get(), menu.Get())) {
                const std::wstring name =
                    read_string(child.Get(), UIA_NamePropertyId);
                if (name == L"Show sidebar" || name == L"Mostrar barra lateral") {
                    return child;
                }
            }
            return nullptr;
        };
        const auto toggle_sidebar = [&]() {
            ComPtr<IUIAutomationElement> settings_button =
                find_by_id(automation.Get(), window.Get(), L"toolbar.settings");
            if (!invoke(settings_button.Get())) {
                return false;
            }
            ComPtr<IUIAutomationElement> item;
            const bool opened = wait_for_app(
                [&] {
                    item = find_sidebar_toggle();
                    return item != nullptr;
                },
                kActionTimeoutMs, process);
            if (!opened) {
                return false;
            }
            ComPtr<IUnknown> unknown;
            ComPtr<IUIAutomationTogglePattern> pattern;
            if (item == nullptr ||
                FAILED(item->GetCurrentPattern(UIA_TogglePatternId, &unknown)) ||
                unknown == nullptr || FAILED(unknown.As(&pattern)) ||
                pattern == nullptr) {
                return false;
            }
            return SUCCEEDED(pattern->Toggle());
        };
        const auto sidebar_present = [&]() {
            ComPtr<IUIAutomationElement> current =
                find_window(automation.Get(), process.id());
            return current != nullptr &&
                   find_by_id(automation.Get(), current.Get(), L"sidebar") != nullptr;
        };
        const auto list_left = [&]() -> long {
            ComPtr<IUIAutomationElement> current =
                find_window(automation.Get(), process.id());
            if (current == nullptr) {
                return LONG_MIN;
            }
            ComPtr<IUIAutomationElement> list = find_by_id(
                automation.Get(), current.Get(), L"pane.primary.list");
            return list != nullptr ? read_rect(list.Get()).left : LONG_MIN;
        };

        check(sidebar_present(), "the sidebar is exposed before hiding");
        const long left_before = list_left();
        const bool hidden_invoked = toggle_sidebar();
        const bool hidden = hidden_invoked && wait_for_app(
            [&] { return !sidebar_present(); }, kActionTimeoutMs, process);
        std::printf("[ %s ] the sidebar can be hidden through the settings menu\n",
                    hidden ? "PASS" : "FAIL");
        check(hidden, "the sidebar disappears when its toggle is switched off");
        const long left_hidden = list_left();
        check(left_before != LONG_MIN && left_hidden != LONG_MIN &&
                  left_hidden <= left_before - 100,
              "the file list takes the space freed by the sidebar");

        const bool shown_invoked = toggle_sidebar();
        const bool shown = shown_invoked && wait_for_app(
            [&] { return sidebar_present(); }, kActionTimeoutMs, process);
        std::printf("[ %s ] the sidebar can be restored through the settings menu\n",
                    shown ? "PASS" : "FAIL");
        check(shown, "the sidebar returns when its toggle is switched on");
        check(list_left() >= left_before - 2,
              "the file list returns to its previous edge");
    }

    ComPtr<IUIAutomationElement> settings =
        find_by_id(automation.Get(), window.Get(), L"toolbar.settings");
    check(invoke(settings.Get()), "the settings button accepts an invoke request");
    ComPtr<IUIAutomationElement> menu;
    const bool menu_opened = wait_for_app(
        [&] {
            ComPtr<IUIAutomationElement> current =
                find_window(automation.Get(), process.id());
            if (current == nullptr) {
                return false;
            }
            menu = find_by_id(automation.Get(), current.Get(), L"menu", TreeScope_Descendants);
            return menu != nullptr;
        },
        kActionTimeoutMs, process);
    std::printf("[ %s ] the settings menu is exposed\n", menu_opened ? "PASS" : "FAIL");
    check(menu_opened, "invoking settings opens an exposed menu");
    if (!menu_opened) {
        std::printf("  process exited: %s\n", process.exited() ? "yes" : "no");
    }
    if (menu != nullptr) {
        const std::vector<ComPtr<IUIAutomationElement>> menu_children =
            children(automation.Get(), menu.Get());
        const RECT menu_rect = read_rect(menu.Get());
        int menu_items = 0;
        bool items_inside = true;
        for (const ComPtr<IUIAutomationElement>& child : menu_children) {
            const RECT item_rect = read_rect(child.Get());
            if (item_rect.right <= item_rect.left || item_rect.bottom <= item_rect.top ||
                item_rect.left < menu_rect.left || item_rect.right > menu_rect.right ||
                item_rect.top < menu_rect.top || item_rect.bottom > menu_rect.bottom) {
                items_inside = false;
            }
            if (read_int(child.Get(), UIA_ControlTypePropertyId) == UIA_MenuItemControlTypeId) {
                ++menu_items;
            }
        }
        std::printf("  menu items: %d\n", menu_items);
        check(menu_items >= 3, "the menu exposes its items");
        check(items_inside, "menu item bounds sit inside the menu");
        bool invoked = false;
        for (const ComPtr<IUIAutomationElement>& child : menu_children) {
            if (read_int(child.Get(), UIA_ControlTypePropertyId) == UIA_MenuItemControlTypeId) {
                invoked = invoke(child.Get());
                break;
            }
        }
        check(invoked, "a menu item accepts an invoke request");
        if (process.exited()) {
            std::printf("  application exit code: 0x%08lX\n",
                        static_cast<unsigned long>(process.exit_code()));
            std::error_code cleanup;
            std::filesystem::remove_all(folder, cleanup);
            std::printf("\nUI smoke test failed.\n");
            if (uninitialize) {
                CoUninitialize();
            }
            return 1;
        }
        const bool menu_closed = wait_for_app(
            [&] {
                ComPtr<IUIAutomationElement> current =
                    find_window(automation.Get(), process.id());
                return current != nullptr &&
                       find_by_id(automation.Get(), current.Get(), L"menu",
                                  TreeScope_Descendants) == nullptr;
            },
            kActionTimeoutMs, process);
        std::printf("[ %s ] invoking a menu item closes the menu\n",
                    menu_closed ? "PASS" : "FAIL");
        check(menu_closed, "the menu disappears after an item runs");
    }

    if (process.exited()) {
        std::printf("  application exit code: 0x%08lX\n",
                    static_cast<unsigned long>(process.exit_code()));
        std::error_code cleanup;
        std::filesystem::remove_all(folder, cleanup);
        std::printf("\nUI smoke test failed.\n");
        if (uninitialize) {
            CoUninitialize();
        }
        return 1;
    }

    // Renaming a folder in one window must follow it in another window that
    // has that folder open, even though each window is its own process.
    if (native_window != nullptr) {
        const std::filesystem::path cross_source =
            std::filesystem::path(folder) / L"cross-window";
        const std::filesystem::path cross_target =
            std::filesystem::path(folder) / L"cross-window-renamed";
        std::error_code cross_cleanup;
        std::filesystem::remove_all(cross_target, cross_cleanup);
        std::filesystem::remove_all(cross_source, cross_cleanup);
        std::filesystem::create_directories(cross_source, cross_cleanup);
        {
            std::ofstream file(cross_source / L"inside.txt", std::ios::binary);
            file << "inside\n";
        }

        Process cross_process;
        if (cross_process.launch(executable, L"--child \"" + cross_source.wstring() + L"\"")) {
            ComPtr<IUIAutomationElement> cross_window;
            const bool cross_ready = wait_for_app(
                [&] {
                    cross_window = find_window(automation.Get(), cross_process.id());
                    if (cross_window == nullptr) {
                        return false;
                    }
                    ComPtr<IUIAutomationElement> cross_list =
                        find_by_id(automation.Get(), cross_window.Get(),
                                   L"pane.primary.list");
                    return cross_list != nullptr &&
                           same_text(read_string(cross_list.Get(), UIA_NamePropertyId),
                                     cross_source.wstring());
                },
                kStartTimeoutMs, cross_process);
            check(cross_ready, "a second window opens the folder for the rename");

            if (cross_ready) {
                ComPtr<IUIAutomationElement> first =
                    find_window(automation.Get(), process.id());
                ComPtr<IUIAutomationElement> first_path =
                    first != nullptr
                        ? find_by_id(automation.Get(), first.Get(), L"toolbar.path")
                        : nullptr;
                check(set_value(first_path.Get(), folder),
                      "the first window returns to the fixture root");

                ComPtr<IUIAutomationElement> cross_row;
                const bool row_ready = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> primary_list =
                            find_by_id(automation.Get(), current.Get(),
                                       L"pane.primary.list");
                        if (primary_list == nullptr ||
                            !same_text(read_string(primary_list.Get(),
                                                   UIA_NamePropertyId),
                                       folder)) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& candidate :
                             children(automation.Get(), primary_list.Get())) {
                            if (same_text(read_string(candidate.Get(),
                                                      UIA_NamePropertyId),
                                          L"cross-window")) {
                                cross_row = candidate;
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, process);
                check(row_ready, "the folder to rename appears in the first window");

                if (row_ready && select(cross_row.Get())) {
                    const HWND first_window = reinterpret_cast<HWND>(native_window);
                    PostMessageW(first_window, WM_KEYDOWN, VK_F2, 0);
                    PostMessageW(first_window, WM_KEYUP, VK_F2, 0);
                    ComPtr<IUIAutomationElement> cross_editor;
                    const bool editor_ready = wait_for_app(
                        [&] {
                            ComPtr<IUIAutomationElement> current =
                                find_window(automation.Get(), process.id());
                            cross_editor =
                                current != nullptr
                                    ? find_by_id(automation.Get(), current.Get(),
                                                 L"rename.editor")
                                    : nullptr;
                            return cross_editor != nullptr;
                        },
                        kActionTimeoutMs, process);
                    check(editor_ready, "F2 opens the rename editor for the folder");
                    if (editor_ready) {
                        check(set_value(cross_editor.Get(), L"cross-window-renamed"),
                              "the folder editor accepts the new name");
                        PostMessageW(first_window, WM_KEYDOWN, VK_RETURN, 0);
                        PostMessageW(first_window, WM_KEYUP, VK_RETURN, 0);
                    }
                }

                const bool cross_renamed = wait_for_app(
                    [&] {
                        return std::filesystem::exists(cross_target / L"inside.txt");
                    },
                    kActionTimeoutMs, process);
                check(cross_renamed, "the folder is renamed on disk");

                const bool cross_followed = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> current =
                            find_window(automation.Get(), cross_process.id());
                        if (current == nullptr) {
                            return false;
                        }
                        ComPtr<IUIAutomationElement> cross_list =
                            find_by_id(automation.Get(), current.Get(),
                                       L"pane.primary.list");
                        if (cross_list == nullptr ||
                            !same_text(read_string(cross_list.Get(),
                                                   UIA_NamePropertyId),
                                       cross_target.wstring())) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& candidate :
                             children(automation.Get(), cross_list.Get())) {
                            if (same_text(read_string(candidate.Get(),
                                                      UIA_NamePropertyId),
                                          L"inside.txt")) {
                                return true;
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, cross_process);
                std::printf("[ %s ] a folder rename follows in another window\n",
                            cross_followed ? "PASS" : "FAIL");
                check(cross_followed,
                      "the second window follows the folder's new path");
            }

            ComPtr<IUIAutomationElement> cross_close =
                cross_window != nullptr
                    ? find_by_id(automation.Get(), cross_window.Get(), L"title.close")
                    : nullptr;
            const bool cross_close_invoked = invoke(cross_close.Get());
            const bool cross_exited =
                cross_close_invoked && cross_process.wait_for_exit(kActionTimeoutMs);
            check(cross_exited, "the cross-window test window closes cleanly");
        }

        std::filesystem::remove_all(cross_target, cross_cleanup);
        std::filesystem::remove_all(cross_source, cross_cleanup);
    }

    // A file named on the command line opens its folder with that file
    // selected, so launching the app for a specific file lands on it.
    {
        Process file_process;
        const std::wstring file_argument =
            (std::filesystem::path(folder) / L"beta.txt").wstring();
        if (file_process.launch(executable, L"--child \"" + file_argument + L"\"")) {
            ComPtr<IUIAutomationElement> file_window;
            const bool file_window_ready = wait_for_app(
                [&] {
                    file_window = find_window(automation.Get(), file_process.id());
                    return file_window != nullptr;
                },
                kActionTimeoutMs, file_process);
            check(file_window_ready, "a second window opens for a file argument");
            if (file_window_ready) {
                const bool file_selected = wait_for_app(
                    [&] {
                        ComPtr<IUIAutomationElement> file_list =
                            find_by_id(automation.Get(), file_window.Get(),
                                       L"pane.primary.list");
                        if (file_list == nullptr) {
                            return false;
                        }
                        for (const ComPtr<IUIAutomationElement>& row :
                             children(automation.Get(), file_list.Get())) {
                            if (same_text(read_string(row.Get(), UIA_NamePropertyId),
                                          L"beta.txt")) {
                                return selected(row.Get());
                            }
                        }
                        return false;
                    },
                    kActionTimeoutMs, file_process);
                std::printf(
                    "[ %s ] a file argument opens its folder with the file selected\n",
                    file_selected ? "PASS" : "FAIL");
                check(file_selected,
                      "the file named on the command line is selected");

                ComPtr<IUIAutomationElement> file_close =
                    find_by_id(automation.Get(), file_window.Get(), L"title.close");
                const bool file_close_invoked = invoke(file_close.Get());
                const bool file_exited =
                    file_close_invoked && file_process.wait_for_exit(kActionTimeoutMs);
                check(file_exited, "the file-argument window closes cleanly");
            }
        }
    }

    ComPtr<IUIAutomationElement> close_window =
        find_window(automation.Get(), process.id());
    ComPtr<IUIAutomationElement> close =
        find_by_id(automation.Get(), close_window.Get(), L"title.close");
    const bool close_invoked = invoke(close.Get());
    const bool exited = close_invoked && process.wait_for_exit(kActionTimeoutMs);
    std::printf("[ %s ] the close button ends the process\n", exited ? "PASS" : "FAIL");
    check(close_invoked, "the close button accepts an invoke request");
    check(exited, "the application exits after the close button runs");
    if (exited) {
        std::printf("  exit code: %lu\n", process.exit_code());
        check(process.exit_code() == 0, "the application exits cleanly");
    } else {
        std::printf("  process exited: %s\n", process.exited() ? "yes" : "no");
    }

    std::error_code cleanup;
    std::filesystem::remove_all(folder, cleanup);

    std::printf("\n%s\n", failures == 0 ? "UI smoke test passed." : "UI smoke test failed.");
    if (uninitialize) {
        CoUninitialize();
    }
    return failures == 0 ? 0 : 1;
}
