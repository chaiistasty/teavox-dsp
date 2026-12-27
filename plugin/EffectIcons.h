#pragma once
#include <array>

// Original 24-unit instrument glyphs. Geometry is built once, then reused by
// navigation and cached chassis; no assets, fonts or animation are involved.
namespace tea_icons {
inline const std::array<juce::Path, 11> &paths() {
    static const auto icons = [] {
        std::array<juce::Path, 11> p;
        const auto line = [](juce::Path &v, float x, float y, float a, float b) {
            v.startNewSubPath(x, y);
            v.lineTo(a, b);
        };
        for (int row = 0; row < 2; ++row)
            for (int col = 0; col < 3; ++col)
                p[0].addRectangle(3.0f + col * 7, 5.0f + row * 9, 4, 5);
        auto &tune = p[1];
        tune.startNewSubPath(2, 15);
        tune.cubicTo(5, 3, 8, 21, 11, 9);
        tune.cubicTo(14, -3, 17, 21, 22, 8);
        line(tune, 3, 21, 21, 21);
        auto &comp = p[2];
        line(comp, 3, 21, 3, 3);
        line(comp, 3, 21, 22, 21);
        line(comp, 5, 19, 12, 12);
        line(comp, 12, 12, 21, 8);
        line(comp, 12, 3, 12, 7);
        auto &deess = p[3];
        for (int x = 3; x < 22; x += 3)
            line(deess, (float)x, 7 + (x % 4), (float)x, 19 - (x % 5));
        line(deess, 3, 4, 21, 4);
        auto &sat = p[4];
        sat.startNewSubPath(2, 17);
        sat.cubicTo(6, 17, 6, 7, 10, 7);
        sat.lineTo(15, 7);
        sat.cubicTo(18, 7, 18, 17, 22, 17);
        line(sat, 8, 3, 8, 21);
        line(sat, 16, 3, 16, 21);
        auto &verb = p[5];
        for (int i = 0; i < 4; ++i) {
            line(verb, 4.0f + i * 5, 4.0f + i * 2, 4.0f + i * 5, 20.0f - i * 2);
        }
        line(verb, 2, 12, 22, 12);
        auto &delay = p[6];
        for (int i = 0; i < 3; ++i) {
            float x = 3.0f + i * 8;
            line(delay, x, 18, x, 6.0f + i * 3);
            line(delay, x, 6.0f + i * 3, x + 4, 6.0f + i * 3);
            line(delay, x + 4, 6.0f + i * 3, x + 4, 18);
        }
        auto &drive = p[7];
        drive.startNewSubPath(2, 16);
        drive.lineTo(6, 16);
        drive.lineTo(6, 6);
        drive.lineTo(12, 6);
        drive.lineTo(12, 18);
        drive.lineTo(18, 18);
        drive.lineTo(18, 8);
        drive.lineTo(22, 8);
        auto &eq = p[8];
        for (int i = 0; i < 3; ++i) {
            float x = 5.0f + i * 7;
            line(eq, x, 3, x, 21);
            eq.addRectangle(x - 3, 6.0f + (i % 2) * 8, 6, 4);
        }
        auto &gate = p[9];
        line(gate, 3, 4, 3, 20);
        line(gate, 21, 4, 21, 20);
        line(gate, 3, 12, 8, 12);
        line(gate, 8, 12, 8, 5);
        line(gate, 8, 5, 16, 5);
        line(gate, 16, 5, 16, 12);
        line(gate, 16, 12, 21, 12);
        auto &leaf = p[10];
        leaf.startNewSubPath(4, 20);
        leaf.cubicTo(1, 8, 7, 2, 21, 2);
        leaf.cubicTo(23, 16, 15, 23, 4, 20);
        leaf.closeSubPath();
        line(leaf, 2, 23, 17, 7);
        line(leaf, 8, 16, 8, 10);
        line(leaf, 11, 13, 17, 13);
        return p;
    }();
    return icons;
}
inline void draw(juce::Graphics &g, int page, juce::Rectangle<float> bounds, juce::Colour colour) {
    if (page < 0 || page >= 11)
        return;
    g.setColour(colour);
    const auto transform =
        juce::AffineTransform::scale(bounds.getWidth() / 24.0f, bounds.getHeight() / 24.0f)
            .translated(bounds.getX(), bounds.getY());
    g.strokePath(
        paths()[(size_t)page],
        juce::PathStrokeType(1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
        transform);
}
} // namespace tea_icons
