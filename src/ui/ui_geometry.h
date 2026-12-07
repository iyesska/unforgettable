#pragma once

#include <d2d1.h>

#include <algorithm>

namespace uf::ui {

struct Modifiers {
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
};

inline bool contains(D2D1_RECT_F rect, float x, float y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

inline bool contains(D2D1_RECT_F rect, D2D1_POINT_2F point) {
    return contains(rect, point.x, point.y);
}

inline D2D1_RECT_F inset(D2D1_RECT_F rect, float amount) {
    return D2D1::RectF(rect.left + amount, rect.top + amount, rect.right - amount,
                       rect.bottom - amount);
}

inline D2D1_RECT_F inset(D2D1_RECT_F rect, float horizontal, float vertical) {
    return D2D1::RectF(rect.left + horizontal, rect.top + vertical, rect.right - horizontal,
                       rect.bottom - vertical);
}

inline float rect_width(D2D1_RECT_F rect) {
    return std::max(0.0f, rect.right - rect.left);
}

inline float rect_height(D2D1_RECT_F rect) {
    return std::max(0.0f, rect.bottom - rect.top);
}

inline D2D1_RECT_F translated(D2D1_RECT_F rect, float dx, float dy) {
    return D2D1::RectF(rect.left + dx, rect.top + dy, rect.right + dx, rect.bottom + dy);
}

constexpr float kTitleBarHeight = 46.0f;
constexpr float kTitleBarTabsLeft = 184.0f;
constexpr float kTitleBarControlsWidth = 138.0f;
constexpr float kToolbarHeight = 56.0f;
constexpr float kSidebarWidth = 236.0f;
constexpr float kStatusBarHeight = 28.0f;
constexpr float kRowHeight = 34.0f;
constexpr float kListHeaderHeight = 32.0f;

} // namespace uf::ui
