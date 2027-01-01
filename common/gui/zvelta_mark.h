#pragma once
// The "zvelta" signature as pen strokes. Units: y up, baseline 0, x-height 10. Each stroke is a start point
// followed by cubic Bezier segments; the rasteriser in pixel_gui.cpp slants it and presses harder downwards.
namespace gui {
struct MarkStroke { float weight; int segments; float p[26]; };
constexpr float kMarkSlant = 0.22f, kMarkThin = 1.15f, kMarkThick = 2.1f;
constexpr MarkStroke kMarkStrokes[] = {
    /* z   */ {0.98f, 4, {0.2f, 7.4f, 1.0f, 9.6f, 2.6f, 10.5f, 4.4f, 9.9f, 6.2f, 9.3f, 7.8f, 9.2f, 9.4f, 10.3f,
                          6.8f, 7.2f, 3.6f, 3.6f, 1.4f, 0.5f, 3.0f, 1.7f, 5.4f, 2.0f, 6.3f, 0.3f}},
    /*  )  */ {0.98f, 3, {6.3f, 0.3f, 7.2f, -1.8f, 4.6f, -5.8f, 0.6f, -6.4f, -2.8f, -6.8f, -3.6f, -4.9f, -0.6f, -3.3f,
                          3.6f, -1.2f, 9.6f, 1.2f, 12.4f, 7.0f}},
    /* v   */ {1.0f, 4, {12.4f, 7.0f, 13.2f, 8.9f, 14.2f, 9.9f, 15.2f, 9.3f, 16.8f, 8.2f, 16.0f, 3.2f, 17.4f, 0.1f,
                         20.4f, 2.8f, 23.0f, 6.2f, 22.9f, 9.9f, 23.2f, 8.5f, 24.4f, 7.7f, 26.2f, 7.9f}},
    /* e   */ {1.0f, 4, {23.2f, 8.6f, 24.6f, 6.8f, 32.2f, 5.6f, 32.6f, 8.3f, 32.8f, 10.4f, 30.0f, 10.7f, 28.3f, 8.2f,
                         26.3f, 5.0f, 26.9f, 0.1f, 30.4f, 0.1f, 33.2f, 0.1f, 35.6f, 2.8f, 37.6f, 6.0f}},
    /* l   */ {1.0f, 4, {37.6f, 6.0f, 40.2f, 10.2f, 42.8f, 14.6f, 41.8f, 16.2f, 40.9f, 17.4f, 38.9f, 14.2f, 38.1f, 9.6f,
                         37.2f, 4.6f, 37.0f, 0.1f, 40.2f, 0.1f, 42.6f, 0.1f, 44.6f, 3.2f, 46.4f, 6.8f}},
    /* t   */ {1.0f, 3, {46.4f, 6.8f, 47.6f, 9.4f, 48.4f, 12.0f, 48.8f, 14.6f, 47.8f, 9.6f, 46.4f, 4.8f, 47.0f, 1.8f,
                         47.5f, -0.4f, 50.4f, -0.3f, 52.8f, 2.4f}},
    /* a   */ {1.0f, 4, {61.0f, 8.7f, 59.2f, 10.9f, 54.2f, 10.1f, 53.0f, 5.0f, 52.3f, 1.2f, 54.6f, -0.5f, 56.8f, 0.7f,
                         59.2f, 2.0f, 60.8f, 5.6f, 61.6f, 9.7f, 60.4f, 5.4f, 59.6f, 1.6f, 61.2f, 0.3f}},
    /*  .  */ {1.0f, 1, {61.2f, 0.3f, 63.2f, -0.9f, 66.4f, 1.2f, 68.8f, 4.6f}},
    /* bar */ {0.9f, 2, {42.4f, 10.7f, 45.4f, 12.9f, 49.0f, 10.6f, 53.6f, 11.2f, 60.4f, 12.2f, 65.6f, 15.8f, 73.4f, 14.6f}},
};
// bounds in units, slant and pen included
constexpr float kMarkX0 = -5.6f, kMarkX1 = 78.0f, kMarkY0 = -7.6f, kMarkY1 = 17.6f;
} // namespace gui
