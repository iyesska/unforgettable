#pragma once

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace uf::services {

enum class PreviewKind {
    None,
    Image,
    Thumbnail,
    Text,
    Archive,
    Unavailable,
};

struct PreviewResult {
    PreviewKind kind = PreviewKind::None;
    std::uint64_t generation = 0;
    std::wstring path;
    std::wstring detail;
    std::wstring text;
    std::uint32_t image_width = 0;
    std::uint32_t image_height = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride = 0;
    /// Premultiplied BGRA pixels for Image results, top-down.
    std::vector<std::uint8_t> pixels;
};

/// What kind of preview this name can produce, based only on its extension.
[[nodiscard]] PreviewKind preview_kind_for(std::wstring_view path, bool is_directory);

/// Converts raw file bytes into a readable snippet: UTF-8 or UTF-16 BOMs are
/// honoured, other encodings fall back to the active code page, control
/// characters are removed and the result is capped at max_chars.
[[nodiscard]] std::wstring make_text_snippet(std::string_view bytes,
                                             std::size_t max_chars = 6000);

/// Reorients premultiplied BGRA pixels according to an EXIF orientation value
/// (1-8), swapping width and height for the rotated variants. Values outside
/// the range and empty pixel buffers are left untouched.
void apply_exif_orientation(PreviewResult& result, std::uint16_t orientation);

/// Decodes one file preview at a time on a background STA thread. Images use
/// WIC, readable files use their first bytes, everything else gets the shell's
/// own thumbnail or large icon. Only the newest requested generation is kept.
/// Shell thumbnail extraction is time-bounded, so a provider that never answers
/// cannot stall later previews.
class PreviewLoader {
public:
    PreviewLoader(HWND notify_window, UINT notify_message);
    ~PreviewLoader();

    PreviewLoader(const PreviewLoader&) = delete;
    PreviewLoader& operator=(const PreviewLoader&) = delete;

    void Request(std::wstring path, bool is_directory, std::uint64_t generation);
    /// Drops any pending request. A decode already in flight still finishes but
    /// its generation will not match and the result is discarded.
    void Cancel();
    /// Returns and clears the result when it matches the generation.
    bool TryTake(std::uint64_t generation, PreviewResult& result);

    void Stop();

private:
    struct Job {
        std::wstring path;
        bool is_directory = false;
        std::uint64_t generation = 0;
    };

    void Run();

    HWND notify_window_ = nullptr;
    UINT notify_message_ = 0;
    std::thread worker_;
    std::mutex request_mutex_;
    std::condition_variable request_cv_;
    std::optional<Job> pending_;
    /// Newest generation the UI asked for; a folder walk stops as soon as it
    /// no longer matches, so navigating away does not keep scanning.
    std::atomic<std::uint64_t> latest_generation_{ 0 };
    bool stop_requested_ = false;

    std::mutex result_mutex_;
    std::optional<PreviewResult> result_;
};

} // namespace uf::services
