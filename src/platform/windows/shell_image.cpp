#include "platform/windows/shell_image.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>

namespace uf::platform {
namespace {

using Microsoft::WRL::ComPtr;

// A provider that never returns leaves its helper thread behind. Capping the
// number of live helpers stops a folder full of broken files from turning a
// slow preview into an unbounded thread and memory leak.
constexpr int kMaxConcurrentShellRequests = 8;

std::atomic<int> g_active_requests{ 0 };

struct ShellRequest {
    ~ShellRequest() {
        if (done != nullptr) {
            CloseHandle(done);
        }
        if (bitmap != nullptr) {
            DeleteObject(bitmap);
        }
    }

    std::wstring path;
    SIZE size{};
    DWORD flags = 0;
    HBITMAP bitmap = nullptr;
    HANDLE done = nullptr;
};

void run_shell_request(std::shared_ptr<ShellRequest> request) {
    const HRESULT com =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ComPtr<IShellItemImageFactory> factory;
    HBITMAP bitmap = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(request->path.c_str(), nullptr,
                                              IID_PPV_ARGS(factory.GetAddressOf())))) {
        if (FAILED(factory->GetImage(request->size, request->flags, &bitmap))) {
            bitmap = nullptr;
        }
    }
    request->bitmap = bitmap;
    SetEvent(request->done);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    g_active_requests.fetch_sub(1, std::memory_order_relaxed);
}

} // namespace

HBITMAP get_shell_bitmap(std::wstring_view path, SIZE size, DWORD flags, DWORD timeout_ms,
                         bool* timed_out) {
    if (timed_out != nullptr) {
        *timed_out = false;
    }
    if (path.empty()) {
        return nullptr;
    }

    int active = g_active_requests.load(std::memory_order_relaxed);
    for (;;) {
        if (active >= kMaxConcurrentShellRequests) {
            return nullptr;
        }
        if (g_active_requests.compare_exchange_weak(active, active + 1,
                                                    std::memory_order_relaxed)) {
            break;
        }
    }

    auto request = std::make_shared<ShellRequest>();
    request->path.assign(path);
    request->size = size;
    request->flags = flags;
    request->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (request->done == nullptr) {
        g_active_requests.fetch_sub(1, std::memory_order_relaxed);
        return nullptr;
    }

    try {
        std::thread(run_shell_request, request).detach();
    } catch (...) {
        g_active_requests.fetch_sub(1, std::memory_order_relaxed);
        return nullptr;
    }

    // The detached helper keeps its own reference, so the state outlives this
    // call even when the provider never finishes.
    const DWORD wait = WaitForSingleObject(request->done, timeout_ms);
    if (wait != WAIT_OBJECT_0) {
        if (timed_out != nullptr) {
            *timed_out = true;
        }
        return nullptr;
    }
    HBITMAP bitmap = request->bitmap;
    request->bitmap = nullptr;
    return bitmap;
}

} // namespace uf::platform
