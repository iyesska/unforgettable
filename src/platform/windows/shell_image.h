#pragma once

#include <windows.h>

#include <string_view>

namespace uf::platform {

/// Requests a shell thumbnail or icon for a file.
///
/// The shell call runs on a short-lived helper thread and is abandoned after
/// `timeout_ms`, because a third-party thumbnail provider can block for an
/// unbounded time (a malformed Office document, a stalled network share, a
/// broken codec). Callers keep their own thread responsive and simply get no
/// bitmap when the provider is too slow.
///
/// Returns a bitmap the caller must release with `DeleteObject`, or nullptr.
/// When `timed_out` is not nullptr it is set to true only when the timeout
/// expired; a prompt failure leaves it false.
HBITMAP get_shell_bitmap(std::wstring_view path, SIZE size, DWORD flags, DWORD timeout_ms,
                         bool* timed_out = nullptr);

} // namespace uf::platform
