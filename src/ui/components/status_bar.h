#pragma once

#include "ui/rendering/renderer.h"
#include "ui/theme/theme.h"
#include "ui/ui_geometry.h"

#include <cstdint>
#include <string>

namespace uf::ui {

struct StatusInfo {
    std::size_t item_count = 0;
    std::size_t folder_count = 0;
    std::size_t file_count = 0;
    std::size_t selected_count = 0;
    std::uint64_t selected_bytes = 0;
    bool selection_includes_folders = false;
    std::uint64_t free_bytes = 0;
    std::uint64_t total_bytes = 0;
    bool has_free_space = false;
    std::uint64_t working_set_bytes = 0;
    double cpu_percent = 0.0;
    bool loading = false;
    std::wstring message;
};

class StatusBar {
public:
    void Layout(D2D1_RECT_F bounds);
    void Paint(Renderer& renderer, const Theme& theme, const StatusInfo& info);

    [[nodiscard]] D2D1_RECT_F bounds() const noexcept;
    /// One line combining the item, selection, disk and process figures,
    /// suitable for the UI Automation status element.
    [[nodiscard]] static std::wstring Describe(const StatusInfo& info);

private:
    D2D1_RECT_F bounds_{};
};

} // namespace uf::ui
