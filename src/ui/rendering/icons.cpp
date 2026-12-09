#include "ui/rendering/icons.h"

#include <algorithm>
#include <cmath>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace uf::ui {
namespace {

struct Painter {
    Renderer& renderer;
    D2D1_RECT_F bounds;
    float scale;
    float ox;
    float oy;
    ID2D1SolidColorBrush* brush;

    D2D1_POINT_2F p(float x, float y) const {
        return D2D1::Point2F(ox + x * scale, oy + y * scale);
    }

    void line(float x1, float y1, float x2, float y2, float width) const {
        renderer.target()->DrawLine(p(x1, y1), p(x2, y2), brush, width);
    }

    void polyline(std::initializer_list<D2D1_POINT_2F> points, float width) const {
        auto it = points.begin();
        D2D1_POINT_2F previous = *it;
        ++it;
        for (; it != points.end(); ++it) {
            renderer.target()->DrawLine(previous, *it, brush, width);
            previous = *it;
        }
    }

    void rounded_rect(float left, float top, float right, float bottom, float radius,
                      float width) const {
        const D2D1_ROUNDED_RECT rect{ D2D1::RectF(p(left, top).x, p(left, top).y,
                                                  p(right, bottom).x, p(right, bottom).y),
                                      radius * scale, radius * scale };
        renderer.target()->DrawRoundedRectangle(rect, brush, width);
    }

    void fill_rounded_rect(float left, float top, float right, float bottom, float radius) const {
        const D2D1_ROUNDED_RECT rect{ D2D1::RectF(p(left, top).x, p(left, top).y,
                                                  p(right, bottom).x, p(right, bottom).y),
                                      radius * scale, radius * scale };
        renderer.target()->FillRoundedRectangle(rect, brush);
    }

    void ellipse(float cx, float cy, float rx, float ry, float width) const {
        renderer.target()->DrawEllipse(D2D1::Ellipse(p(cx, cy), rx * scale, ry * scale), brush,
                                       width);
    }

    void fill_ellipse(float cx, float cy, float rx, float ry) const {
        renderer.target()->FillEllipse(D2D1::Ellipse(p(cx, cy), rx * scale, ry * scale), brush);
    }
};

D2D1_COLOR_F with_alpha(D2D1_COLOR_F color, float alpha) {
    return D2D1::ColorF(color.r, color.g, color.b, std::clamp(color.a * alpha, 0.0f, 1.0f));
}

void draw_folder(Painter& paint, float width) {
    paint.fill_rounded_rect(3.2f, 7.0f, 20.8f, 20.0f, 2.6f);
    paint.rounded_rect(3.2f, 7.0f, 20.8f, 20.0f, 2.6f, width);
    paint.polyline({ paint.p(3.2f, 8.0f), paint.p(3.2f, 5.6f), paint.p(8.8f, 5.6f),
                     paint.p(10.6f, 8.0f) },
                   width);
}

void draw_file(Painter& paint, float width) {
    paint.rounded_rect(6.0f, 2.8f, 18.2f, 21.2f, 2.0f, width);
    paint.polyline({ paint.p(13.1f, 2.8f), paint.p(18.2f, 8.0f), paint.p(13.1f, 8.0f),
                     paint.p(13.1f, 3.4f) },
                   width);
    paint.line(8.8f, 12.0f, 15.2f, 12.0f, width);
    paint.line(8.8f, 15.3f, 15.2f, 15.3f, width);
    paint.line(8.8f, 18.5f, 12.8f, 18.5f, width);
}

void draw_drive(Painter& paint, float width) {
    paint.rounded_rect(2.6f, 7.4f, 21.4f, 17.2f, 2.4f, width);
    paint.line(4.0f, 12.2f, 20.0f, 12.2f, width);
    paint.fill_ellipse(17.4f, 14.8f, 0.85f, 0.85f);
    paint.fill_ellipse(14.6f, 14.8f, 0.85f, 0.85f);
}

void draw_home(Painter& paint, float width) {
    paint.polyline({ paint.p(3.2f, 11.4f), paint.p(12.0f, 3.7f), paint.p(20.8f, 11.4f) }, width);
    paint.polyline({ paint.p(5.4f, 10.6f), paint.p(5.4f, 20.0f), paint.p(18.6f, 20.0f),
                     paint.p(18.6f, 10.6f) },
                   width);
    paint.rounded_rect(10.1f, 14.2f, 13.9f, 20.0f, 0.6f, width);
}

void draw_desktop(Painter& paint, float width) {
    paint.rounded_rect(2.7f, 4.5f, 21.3f, 16.6f, 1.9f, width);
    paint.line(12.0f, 16.8f, 12.0f, 20.2f, width);
    paint.line(8.0f, 20.2f, 16.0f, 20.2f, width);
}

void draw_download(Painter& paint, float width) {
    paint.line(12.0f, 3.5f, 12.0f, 15.0f, width);
    paint.polyline({ paint.p(6.8f, 10.1f), paint.p(12.0f, 15.3f), paint.p(17.2f, 10.1f) }, width);
    paint.polyline({ paint.p(4.0f, 15.4f), paint.p(4.0f, 20.3f), paint.p(20.0f, 20.3f),
                     paint.p(20.0f, 15.4f) },
                   width);
}

void draw_pictures(Painter& paint, float width) {
    paint.rounded_rect(2.8f, 4.7f, 21.2f, 19.3f, 2.3f, width);
    paint.fill_ellipse(8.0f, 9.5f, 1.35f, 1.35f);
    paint.polyline({ paint.p(4.5f, 17.6f), paint.p(9.6f, 12.4f), paint.p(13.4f, 16.2f),
                     paint.p(16.3f, 13.2f), paint.p(19.8f, 17.6f) },
                   width);
}

void draw_music(Painter& paint, float width) {
    paint.line(15.8f, 4.2f, 15.8f, 16.5f, width);
    paint.line(15.8f, 5.2f, 11.5f, 6.3f, width);
    paint.fill_ellipse(9.8f, 17.3f, 2.4f, 1.9f);
    paint.fill_ellipse(14.3f, 16.5f, 2.4f, 1.9f);
}

void draw_videos(Painter& paint, float width) {
    paint.rounded_rect(2.8f, 5.1f, 21.2f, 18.9f, 2.5f, width);
    ComPtr<ID2D1PathGeometry> triangle;
    if (SUCCEEDED(paint.renderer.d2d_factory()->CreatePathGeometry(&triangle))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(triangle->Open(&sink))) {
            sink->BeginFigure(paint.p(10.0f, 8.0f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(paint.p(16.6f, 12.0f));
            sink->AddLine(paint.p(10.0f, 16.0f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            paint.renderer.target()->FillGeometry(triangle.Get(), paint.brush);
        }
    }
}

void draw_documents(Painter& paint, float width) {
    paint.rounded_rect(5.0f, 2.8f, 19.0f, 21.2f, 1.8f, width);
    paint.line(8.2f, 8.0f, 15.8f, 8.0f, width);
    paint.line(8.2f, 12.0f, 15.8f, 12.0f, width);
    paint.line(8.2f, 16.0f, 13.3f, 16.0f, width);
}

void draw_gear(Painter& paint, float width) {
    paint.ellipse(12.0f, 12.0f, 4.0f, 4.0f, width);
    paint.fill_ellipse(12.0f, 12.0f, 1.15f, 1.15f);
    for (int index = 0; index < 8; ++index) {
        const float angle = static_cast<float>(index) * 3.14159265f / 4.0f;
        const float inner = 6.7f;
        const float outer = 9.3f;
        paint.line(12.0f + std::cos(angle) * inner, 12.0f + std::sin(angle) * inner,
                   12.0f + std::cos(angle) * outer, 12.0f + std::sin(angle) * outer, width);
    }
}

void draw_refresh(Painter& paint, float width) {
    ComPtr<ID2D1PathGeometry> path;
    if (SUCCEEDED(paint.renderer.d2d_factory()->CreatePathGeometry(&path))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(path->Open(&sink))) {
            sink->BeginFigure(paint.p(19.2f, 11.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT arc{};
            arc.point = paint.p(6.0f, 8.0f);
            arc.size = D2D1::SizeF(7.0f * paint.scale, 7.0f * paint.scale);
            arc.rotationAngle = 0.0f;
            arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            arc.arcSize = D2D1_ARC_SIZE_LARGE;
            sink->AddArc(&arc);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            paint.renderer.target()->DrawGeometry(path.Get(), paint.brush, width);
        }
    }
    paint.polyline({ paint.p(4.2f, 4.4f), paint.p(4.4f, 9.0f), paint.p(9.0f, 8.6f) }, width);
}

void draw_alert(Painter& paint, float width) {
    ComPtr<ID2D1PathGeometry> path;
    if (SUCCEEDED(paint.renderer.d2d_factory()->CreatePathGeometry(&path))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(path->Open(&sink))) {
            sink->BeginFigure(paint.p(12.0f, 3.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(paint.p(21.5f, 20.4f));
            sink->AddLine(paint.p(2.5f, 20.4f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            paint.renderer.target()->DrawGeometry(path.Get(), paint.brush, width);
        }
    }
    paint.line(12.0f, 9.2f, 12.0f, 14.6f, width);
    paint.fill_ellipse(12.0f, 17.2f, 0.95f, 0.95f);
}

} // namespace

void draw_icon(Renderer& renderer, Icon icon, D2D1_RECT_F bounds, D2D1_COLOR_F color,
               float stroke) {
    if (icon == Icon::None || renderer.target() == nullptr) {
        return;
    }
    ID2D1SolidColorBrush* brush = renderer.brush(color);
    if (brush == nullptr) {
        return;
    }

    const float width = std::max(1.0f, std::min(bounds.right - bounds.left, bounds.bottom - bounds.top));
    const float scale = width / 24.0f;
    Painter paint{ renderer,
                   bounds,
                   scale,
                   bounds.left + ((bounds.right - bounds.left) - width) * 0.5f,
                   bounds.top + ((bounds.bottom - bounds.top) - width) * 0.5f,
                   brush };

    auto line_weight = [&](float base = 1.0f) { return std::max(1.0f, stroke * base); };
    const float line_width = line_weight();

    switch (icon) {
    case Icon::Home:
        draw_home(paint, line_width);
        break;
    case Icon::Desktop:
        draw_desktop(paint, line_width);
        break;
    case Icon::Downloads:
        draw_download(paint, line_width);
        break;
    case Icon::Documents:
        draw_documents(paint, line_width);
        break;
    case Icon::Pictures:
        draw_pictures(paint, line_width);
        break;
    case Icon::Music:
        draw_music(paint, line_width);
        break;
    case Icon::Videos:
        draw_videos(paint, line_width);
        break;
    case Icon::Folder: {
        ID2D1SolidColorBrush* fill = renderer.brush(with_alpha(color, 0.16f));
        if (fill != nullptr) {
            ID2D1SolidColorBrush* old = paint.brush;
            paint.brush = fill;
            draw_folder(paint, 0.0f);
            paint.brush = old;
        }
        draw_folder(paint, line_width);
        break;
    }
    case Icon::File:
        draw_file(paint, line_width);
        break;
    case Icon::Drive:
        draw_drive(paint, line_width);
        break;
    case Icon::Back:
        paint.line(19.5f, 12.0f, 5.0f, 12.0f, line_width);
        paint.polyline({ paint.p(10.2f, 6.7f), paint.p(4.9f, 12.0f), paint.p(10.2f, 17.3f) },
                       line_width);
        break;
    case Icon::Forward:
        paint.line(4.5f, 12.0f, 19.0f, 12.0f, line_width);
        paint.polyline({ paint.p(13.8f, 6.7f), paint.p(19.1f, 12.0f), paint.p(13.8f, 17.3f) },
                       line_width);
        break;
    case Icon::Up:
        paint.line(12.0f, 20.0f, 12.0f, 4.8f, line_width);
        paint.polyline({ paint.p(6.7f, 10.1f), paint.p(12.0f, 4.8f), paint.p(17.3f, 10.1f) },
                       line_width);
        break;
    case Icon::Refresh:
        draw_refresh(paint, line_width);
        break;
    case Icon::Search:
        paint.ellipse(10.6f, 10.6f, 6.3f, 6.3f, line_width);
        paint.line(15.2f, 15.2f, 20.0f, 20.0f, line_width);
        break;
    case Icon::ChevronLeft:
        paint.polyline({ paint.p(14.8f, 5.6f), paint.p(8.6f, 12.0f), paint.p(14.8f, 18.4f) },
                       line_width);
        break;
    case Icon::ChevronRight:
        paint.polyline({ paint.p(9.2f, 5.6f), paint.p(15.4f, 12.0f), paint.p(9.2f, 18.4f) },
                       line_width);
        break;
    case Icon::ChevronDown:
        paint.polyline({ paint.p(5.8f, 9.0f), paint.p(12.0f, 15.2f), paint.p(18.2f, 9.0f) },
                       line_width);
        break;
    case Icon::ChevronUp:
        paint.polyline({ paint.p(5.8f, 15.0f), paint.p(12.0f, 8.8f), paint.p(18.2f, 15.0f) },
                       line_width);
        break;
    case Icon::Gear:
        draw_gear(paint, line_width);
        break;
    case Icon::Pencil:
        paint.polyline({ paint.p(4.5f, 19.5f), paint.p(5.2f, 15.3f), paint.p(16.0f, 4.5f),
                         paint.p(19.5f, 8.0f), paint.p(8.7f, 18.8f), paint.p(4.5f, 19.5f) },
                       line_width);
        paint.line(14.4f, 6.1f, 17.9f, 9.6f, line_width);
        break;
    case Icon::Check:
        paint.polyline({ paint.p(4.6f, 12.7f), paint.p(9.5f, 17.6f), paint.p(19.5f, 6.8f) },
                       line_width);
        break;
    case Icon::Plus:
        paint.line(12.0f, 4.8f, 12.0f, 19.2f, line_width);
        paint.line(4.8f, 12.0f, 19.2f, 12.0f, line_width);
        break;
    case Icon::Close:
        paint.line(5.5f, 5.5f, 18.5f, 18.5f, line_width);
        paint.line(18.5f, 5.5f, 5.5f, 18.5f, line_width);
        break;
    case Icon::Minimize:
        paint.line(5.5f, 12.0f, 18.5f, 12.0f, line_width);
        break;
    case Icon::Maximize:
        paint.rounded_rect(5.5f, 5.5f, 18.5f, 18.5f, 0.8f, line_width);
        break;
    case Icon::Restore:
        paint.rounded_rect(4.2f, 7.0f, 16.0f, 19.0f, 0.8f, line_width);
        paint.polyline({ paint.p(7.9f, 4.6f), paint.p(19.5f, 4.6f), paint.p(19.5f, 15.5f) },
                       line_width);
        break;
    case Icon::External:
        paint.polyline({ paint.p(13.0f, 4.0f), paint.p(20.0f, 4.0f), paint.p(20.0f, 11.0f) },
                       line_width);
        paint.line(20.0f, 4.0f, 10.0f, 14.0f, line_width);
        paint.polyline({ paint.p(16.0f, 12.0f), paint.p(16.0f, 20.0f), paint.p(4.0f, 20.0f),
                         paint.p(4.0f, 8.0f), paint.p(12.0f, 8.0f) },
                       line_width);
        break;
    case Icon::Copy:
        paint.rounded_rect(8.0f, 8.0f, 20.0f, 20.0f, 1.8f, line_width);
        paint.polyline({ paint.p(15.5f, 4.0f), paint.p(4.0f, 4.0f), paint.p(4.0f, 15.5f) },
                       line_width);
        break;
    case Icon::Star:
        paint.polyline({ paint.p(12.0f, 3.0f), paint.p(14.35f, 8.76f), paint.p(20.56f, 9.22f),
                         paint.p(15.80f, 13.24f), paint.p(17.29f, 19.28f),
                         paint.p(12.0f, 16.0f), paint.p(6.71f, 19.28f),
                         paint.p(8.20f, 13.24f), paint.p(3.44f, 9.22f),
                         paint.p(9.65f, 8.76f), paint.p(12.0f, 3.0f) },
                       line_width);
        break;
    case Icon::Info:
        paint.ellipse(12.0f, 12.0f, 9.0f, 9.0f, line_width);
        paint.line(12.0f, 10.7f, 12.0f, 17.0f, line_width);
        paint.fill_ellipse(12.0f, 7.3f, 0.95f, 0.95f);
        break;
    case Icon::Alert:
        draw_alert(paint, line_width);
        break;
    case Icon::Split:
        paint.rounded_rect(3.4f, 4.8f, 20.6f, 19.2f, 2.2f, line_width);
        paint.line(12.0f, 4.8f, 12.0f, 19.2f, line_width);
        break;
    case Icon::Network:
        paint.ellipse(12.0f, 12.0f, 7.5f, 7.5f, line_width);
        paint.ellipse(12.0f, 12.0f, 3.2f, 7.5f, line_width);
        paint.line(4.5f, 12.0f, 19.5f, 12.0f, line_width);
        break;
    case Icon::Cloud:
        paint.polyline({ paint.p(7.0f, 18.2f), paint.p(5.2f, 16.4f), paint.p(5.5f, 13.8f),
                         paint.p(7.5f, 12.5f), paint.p(8.4f, 10.0f), paint.p(10.9f, 8.3f),
                         paint.p(13.7f, 8.8f), paint.p(15.5f, 10.9f), paint.p(17.9f, 11.5f),
                         paint.p(19.2f, 13.7f), paint.p(18.6f, 16.6f), paint.p(16.7f, 18.2f),
                         paint.p(7.0f, 18.2f) },
                       line_width);
        break;
    case Icon::None:
        break;
    }
}

} // namespace uf::ui
