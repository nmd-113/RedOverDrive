#include "ui.h"

#include <objidl.h>
#include <gdiplus.h>

namespace at {

void Canvas::icon(Glyph glyph, int x, int y, int size, COLORREF color) const {
    using namespace Gdiplus;
    if (glyph == Glyph::none) return;
    const auto bounds = rect(x, y, size, size);
    const float extent = static_cast<float>(std::min(bounds.right - bounds.left, bounds.bottom - bounds.top));
    Graphics graphics(dc);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    graphics.TranslateTransform((bounds.left + bounds.right - extent) / 2, (bounds.top + bounds.bottom - extent) / 2);
    graphics.ScaleTransform(extent / 24, extent / 24);
    const Gdiplus::Color ink(255, GetRValue(color), GetGValue(color), GetBValue(color));
    Pen pen(ink, 1.9f);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    pen.SetLineJoin(LineJoinRound);

    const auto line = [&](int x1, int y1, int x2, int y2) { graphics.DrawLine(&pen, x1, y1, x2, y2); };
    const auto path = [&](std::initializer_list<Point> points) {
        graphics.DrawLines(&pen, points.begin(), static_cast<INT>(points.size()));
    };
    switch (glyph) {
    case Glyph::none:
        break;
    case Glyph::home:
        path({{2, 11}, {12, 3}, {22, 11}});
        path({{5, 9}, {5, 21}, {10, 21}, {10, 15}, {14, 15}, {14, 21}, {19, 21}, {19, 9}});
        break;
    case Glyph::gamepad: {
        GraphicsPath outline;
        outline.AddLine(8, 6, 16, 6);
        outline.AddBezier(16.0f, 6.0f, 19.5f, 6.0f, 20.5f, 9.0f, 21.5f, 15.0f);
        outline.AddBezier(21.5f, 15.0f, 22.2f, 19.0f, 19.5f, 20.0f, 17.5f, 17.5f);
        outline.AddLine(17.5f, 17.5f, 16.0f, 16.0f);
        outline.AddLine(16, 16, 8, 16);
        outline.AddLine(8.0f, 16.0f, 6.5f, 17.5f);
        outline.AddBezier(6.5f, 17.5f, 4.5f, 20.0f, 1.8f, 19.0f, 2.5f, 15.0f);
        outline.AddBezier(2.5f, 15.0f, 3.5f, 9.0f, 4.5f, 6.0f, 8.0f, 6.0f);
        outline.CloseFigure();
        graphics.DrawPath(&pen, &outline);
        line(6, 11, 10, 11);
        line(8, 9, 8, 13);
        const SolidBrush dot(ink);
        graphics.FillEllipse(&dot, 14.3f, 9.5f, 2.4f, 2.4f);
        graphics.FillEllipse(&dot, 17.0f, 11.6f, 2.4f, 2.4f);
        break;
    }
    case Glyph::gauge:
        graphics.DrawArc(&pen, 3, 5, 18, 18, 148, 244);
        line(12, 14, 17, 10);
        graphics.DrawEllipse(&pen, 11, 13, 2, 2);
        line(7, 18, 17, 18);
        break;
    case Glyph::chip:
        graphics.DrawRectangle(&pen, 6, 6, 12, 12);
        graphics.DrawRectangle(&pen, 10, 10, 4, 4);
        for (const int pin : {9, 15}) {
            line(pin, 3, pin, 6);
            line(pin, 18, pin, 21);
            line(3, pin, 6, pin);
            line(18, pin, 21, pin);
        }
        break;
    case Glyph::sliders: {
        constexpr int stops[]{9, 15, 10};
        for (int i = 0; i < 3; ++i) {
            const int row = 5 + i * 7;
            line(3, row, stops[i] - 2, row);
            line(stops[i] + 2, row, 21, row);
            graphics.DrawEllipse(&pen, stops[i] - 2, row - 2, 4, 4);
        }
        break;
    }
    case Glyph::chevronDown:
        path({{6, 9}, {12, 15}, {18, 9}});
        break;
    case Glyph::refresh:
        graphics.DrawArc(&pen, 4, 4, 16, 16, 44, 284);
        path({{20, 3}, {20, 8}, {15, 8}});
        break;
    case Glyph::play:
        graphics.DrawPolygon(&pen, std::array{Point{7, 4}, Point{19, 12}, Point{7, 20}}.data(), 3);
        break;
    case Glyph::plus:
        line(12, 5, 12, 19);
        [[fallthrough]];
    case Glyph::minus:
        line(5, 12, 19, 12);
        break;
    case Glyph::close:
        line(6, 6, 18, 18);
        line(18, 6, 6, 18);
        break;
    case Glyph::check:
        path({{4, 12}, {9, 17}, {20, 6}});
        break;
    case Glyph::search:
        graphics.DrawEllipse(&pen, 4, 4, 11, 11);
        line(14, 14, 20, 20);
        break;
    case Glyph::folder:
        path({{3, 19}, {3, 6}, {9, 6}, {11, 8}, {21, 8}, {21, 19}, {3, 19}});
        break;
    case Glyph::monitor:
        graphics.DrawRectangle(&pen, 3, 4, 18, 12);
        line(12, 16, 12, 20);
        line(8, 20, 16, 20);
        break;
    case Glyph::copy:
        path({{15, 7}, {15, 3}, {4, 3}, {4, 16}, {7, 16}});
        graphics.DrawRectangle(&pen, 9, 8, 11, 13);
        break;
    case Glyph::trash:
        line(4, 6, 20, 6);
        path({{9, 6}, {9, 3}, {15, 3}, {15, 6}});
        path({{6, 6}, {7, 21}, {17, 21}, {18, 6}});
        line(10, 10, 10, 17);
        line(14, 10, 14, 17);
        break;
    case Glyph::importFile:
        line(12, 3, 12, 14);
        path({{8, 10}, {12, 14}, {16, 10}});
        path({{4, 16}, {4, 21}, {20, 21}, {20, 16}});
        break;
    case Glyph::exportFile:
        line(12, 3, 12, 14);
        path({{8, 7}, {12, 3}, {16, 7}});
        path({{4, 16}, {4, 21}, {20, 21}, {20, 16}});
        break;
    }
}

} // namespace at
