// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <pantheon/ui/Hardware.h>

namespace ui
{
// The level of a sound over the last seconds, on glass: the engine's peak meter is pushed in once per timer tick and drawn in dB, newest on the right.
// A delay's echoes or a reverb's tail can be read off it: how loud, how even, and when it is gone.
class LevelHistory
{
public:
    static constexpr int kPoints = 240; // eight seconds at 30 Hz
    static constexpr float kFloorDb = -60.0f;

    void push (float peak) noexcept
    {
        std::copy (points.begin() + 1, points.end(), points.begin());
        points.back() = std::max (kFloorDb, 20.0f * std::log10 (std::max (peak, 1.0e-6f)));
    }
    float loudestDb() const noexcept { return *std::max_element (points.begin(), points.end()); }
    float nowDb() const noexcept { return points.back(); }

    void draw (juce::Graphics& g, juce::Rectangle<float> glass, const juce::String& title, juce::Colour colour) const
    {
        hw::drawGlass (g, glass, 4.0f, colour);
        const auto r = glass.reduced (12.0f, 18.0f).withTrimmedLeft (22.0f);
        g.setFont (lcdFont (9.5f));
        for (int d = 0; d >= (int) kFloorDb; d -= 12)
        {
            const float y = r.getY() + r.getHeight() * (float) d / kFloorDb;
            g.setColour (colours::glassGrid);
            g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
            g.setColour (colours::dim);
            g.drawText (juce::String (d), juce::Rectangle<float> (glass.getX() + 4.0f, y - 7.0f, 26.0f, 14.0f), juce::Justification::centredRight);
        }
        juce::Path line;
        for (int i = 0; i < kPoints; ++i)
        {
            const float x = r.getX() + r.getWidth() * (float) i / (float) (kPoints - 1);
            const float y = r.getY() + r.getHeight() * juce::jlimit (0.0f, 1.0f, points[(size_t) i] / kFloorDb);
            i == 0 ? line.startNewSubPath (x, y) : line.lineTo (x, y);
        }
        juce::Path area (line);
        area.lineTo (r.getBottomRight());
        area.lineTo (r.getBottomLeft());
        area.closeSubPath();
        g.setColour (colour.withAlpha (0.25f));
        g.fillPath (area);
        g.setColour (colour);
        g.strokePath (line, juce::PathStrokeType (1.4f));
        hw::drawLabel (g, title, { (int) glass.getX() + 36, (int) glass.getY() + 4, (int) glass.getWidth() - 48, 11 }, juce::Justification::left, colours::dim, 8.0f);
        hw::drawGlassOverlay (g, glass, 4.0f, false);
    }

private:
    std::array<float, kPoints> points = [] { std::array<float, kPoints> a {}; a.fill (kFloorDb); return a; }();
};
} // namespace ui
