#include "ui/theme/theme.h"

namespace uf::ui {

Theme make_theme(bool use_light_theme) {
    Theme theme;
    theme.dark = !use_light_theme;

    if (!use_light_theme) {
        theme.window = rgb(0x08090B);
        theme.chrome = rgb(0x0B0C0F);
        theme.content = rgb(0x101115);
        theme.raised = rgb(0x17181D);
        theme.hover = rgb(0x1C1D23);
        theme.active = rgb(0x232530);
        theme.border = rgb(0x222329);
        theme.border_strong = rgb(0x2E3038);
        theme.text = rgb(0xEDEDF1);
        theme.text_secondary = rgb(0xA3A4AD);
        theme.text_muted = rgb(0x898B95);
        theme.accent = rgb(0x928CFF);
        theme.accent_hover = rgb(0xA9A3FF);
        theme.accent_soft = rgb(0x242138);
        theme.selection = rgb(0x1E2131);
        theme.danger = rgb(0xE5484D);
        theme.danger_hover = rgb(0xC93C40);
        theme.on_danger = rgb(0xFFFFFF);
        theme.scrollbar = rgb(0x373943, 0.72F);
        theme.scrollbar_hover = rgb(0x50525E);
        theme.shadow = rgb(0x000000, 0.55F);
        theme.warning = rgb(0xE8B45A);
    } else {
        theme.window = rgb(0xF6F6F8);
        theme.chrome = rgb(0xF3F3F5);
        theme.content = rgb(0xFFFFFF);
        theme.raised = rgb(0xFFFFFF);
        theme.hover = rgb(0xF1F1F4);
        theme.active = rgb(0xEAEAF0);
        theme.border = rgb(0xE6E6EB);
        theme.border_strong = rgb(0xD7D8DF);
        theme.text = rgb(0x141519);
        theme.text_secondary = rgb(0x5E606A);
        theme.text_muted = rgb(0x6D7079);
        theme.accent = rgb(0x5B55D6);
        theme.accent_hover = rgb(0x4A44C4);
        theme.accent_soft = rgb(0xEFEEFF);
        theme.selection = rgb(0xF0EFFF);
        theme.danger = rgb(0xD63B3F);
        theme.danger_hover = rgb(0xB92E32);
        theme.on_danger = rgb(0xFFFFFF);
        theme.scrollbar = rgb(0xC4C5CD, 0.85F);
        theme.scrollbar_hover = rgb(0xA5A6B0);
        theme.shadow = rgb(0x1A1A20, 0.16F);
        theme.warning = rgb(0x9A6800);
    }

    return theme;
}

D2D1_COLOR_F mix_color(D2D1_COLOR_F base, D2D1_COLOR_F overlay, float amount) {
    return D2D1::ColorF(base.r + (overlay.r - base.r) * amount,
                        base.g + (overlay.g - base.g) * amount,
                        base.b + (overlay.b - base.b) * amount,
                        base.a + (overlay.a - base.a) * amount);
}

} // namespace uf::ui
