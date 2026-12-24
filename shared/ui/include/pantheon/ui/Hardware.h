// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <cmath>

// The look of the plugins: a piece of vintage studio hardware in warm pastels. Cream faceplates with brown screws, recessed
// paper-pale windows for everything that is a display, lamps for every verdict, switches that light up pink. Everything here is
// drawn from code (no image or font files ship with a plugin), and nothing is random at run time, so the screenshots in
// each plugin's docs/ are reproducible.
//
// The palette is four colours, used as they are for surfaces and metal: cream, pink, mauve and brown. None of the last three is dark enough
// to be read as small print or a thin line on cream, so each has a deeper shade of its own hue for that: ink and dim (brown), highlight (pink)
// and accent (mauve). Every colour that is written in is at least 4.5:1 on the faceplate and on the glass (ThemisSmoke checks it).
namespace colours
{
inline const juce::Colour cream { 0xfffbebda }, pink { 0xfff8bed7 }, mauve { 0xffc092ad }, brown { 0xff92745b }; // the palette

inline const juce::Colour background { 0xfff1dcc6 };   // chassis: cream in the shade
inline const juce::Colour panel { cream };             // module faceplate
inline const juce::Colour panelEdge { 0xffd9bfa6 };    // grooves, slots, switch caps
inline const juce::Colour text { 0xff46301f };         // ink / strong read-out
inline const juce::Colour dim { 0xff7a5c44 };          // engraved secondary text
inline const juce::Colour accent { 0xff7d4a86 };       // deep mauve: the data (the target band, the scope trace)
inline const juce::Colour highlight { 0xffb0366e };    // deep pink: read-outs, what is selected, the lamp of a lit switch
inline const juce::Colour good { 0xff3b7546 };
inline const juce::Colour warn { 0xffa3540c };
inline const juce::Colour bad { 0xffbb2a25 };
inline const juce::Colour lampInk { 0xff3a2618 };      // print on a lit lamp or switch (see lit())
inline const juce::Colour glass { 0xfffff8f0 };        // a display that is off
inline const juce::Colour glassGrid { 0xffecd9c8 };    // graticule lines on the glass
inline const juce::Colour shade { 0xff3f2a1b };        // every shadow and outline: a warm brown, never black

// The pastel a switch, a key or a node is filled with while it is lit in `colour`, light enough for lampInk to be printed on it.
inline juce::Colour lit (juce::Colour colour)
{
    return colour == highlight ? pink : colour == accent ? mauve : colour.interpolatedWith (cream, 0.52f);
}
} // namespace colours

namespace ui
{
inline juce::Font font (float height, int styleFlags = juce::Font::plain)
{
    return juce::Font (juce::FontOptions (height, styleFlags));
}

// Engraved / silkscreened label type: small, bold, letter-spaced capitals.
inline juce::Font labelFont (float height = 10.5f)
{
    return juce::Font (juce::FontOptions (height, juce::Font::bold).withKerningFactor (0.07f));
}

// The type of a digital read-out.
inline juce::Font lcdFont (float height = 11.5f, int styleFlags = juce::Font::plain)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), height, styleFlags));
}

// The wordmark.
inline juce::Font wordmarkFont (float height)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultSerifFontName(), height, juce::Font::bold).withKerningFactor (0.18f));
}

namespace hw
{
// A seamless tile of fine horizontal streaks, drawn over a base colour to make it look brushed.
inline const juce::Image& brushedTile()
{
    static const juce::Image tile = [] {
        constexpr int size = 256, blur = 14;
        juce::Image img (juce::Image::ARGB, size, size, true);
        juce::Image::BitmapData data (img, juce::Image::BitmapData::writeOnly);
        juce::Random rng (20240607);
        for (int y = 0; y < size; ++y)
        {
            float row[size], smooth[size];
            const float rowLevel = rng.nextFloat() * 2.0f - 1.0f;
            for (float& v : row)
                v = rng.nextFloat() * 2.0f - 1.0f;
            for (int x = 0; x < size; ++x) // circular box blur along x: streaks, and the tile wraps
            {
                float sum = 0.0f;
                for (int k = -blur; k <= blur; ++k)
                    sum += row[(x + k + size) % size];
                smooth[x] = sum / static_cast<float> (2 * blur + 1);
            }
            for (int x = 0; x < size; ++x)
            {
                const float v = juce::jlimit (-1.0f, 1.0f, smooth[x] * 3.0f + rowLevel * 0.35f);
                data.setPixelColour (x, y, v > 0.0f ? juce::Colours::white.withAlpha (v * 0.16f) : colours::brown.withAlpha (-v * 0.07f));
            }
        }
        return img;
    }();
    return tile;
}

inline void fillMetal (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour base, float corner = 0.0f)
{
    juce::Path shape;
    shape.addRoundedRectangle (area, corner);
    g.setColour (base);
    g.fillPath (shape);
    g.saveState();
    g.reduceClipRegion (shape);
    g.setTiledImageFill (brushedTile(), 0, 0, 1.0f);
    g.fillRect (area);
    g.restoreState();
}

inline void drawScrew (juce::Graphics& g, juce::Point<float> c, float radius = 3.0f)
{
    g.setColour (colours::shade.withAlpha (0.55f));
    g.fillEllipse (juce::Rectangle<float> (radius * 2.0f + 1.0f, radius * 2.0f + 1.0f).withCentre (c + juce::Point<float> (0.0f, 0.7f)));
    g.setGradientFill (juce::ColourGradient (colours::brown.brighter (0.5f), c.x - radius, c.y - radius, colours::brown.darker (0.5f), c.x + radius, c.y + radius, false));
    g.fillEllipse (juce::Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (c));
    // the slot, at an angle that depends on where the screw is, as no two are ever turned the same
    const float angle = std::fmod (c.x * 0.37f + c.y * 0.91f, 3.1416f);
    const juce::Point<float> d (std::cos (angle) * radius * 0.78f, std::sin (angle) * radius * 0.78f);
    g.setColour (colours::shade.withAlpha (0.7f));
    g.drawLine (c.x - d.x, c.y - d.y, c.x + d.x, c.y + d.y, 1.0f);
}

// A module of the rack: brushed faceplate, bevelled edge, a screw in each corner.
inline void drawModule (juce::Graphics& g, juce::Rectangle<float> area, bool screws = true)
{
    constexpr float corner = 6.0f;
    g.setColour (colours::shade.withAlpha (0.22f)); // the gap it sits in
    g.fillRoundedRectangle (area.expanded (1.0f), corner + 1.0f);
    fillMetal (g, area, colours::panel, corner);
    g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.30f), 0.0f, area.getY(), colours::brown.withAlpha (0.10f), 0.0f, area.getBottom(), false));
    g.fillRoundedRectangle (area, corner);
    g.setColour (colours::brown.withAlpha (0.65f)); // the edge
    g.drawRoundedRectangle (area.reduced (0.5f), corner, 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.60f)); // and the light on its bevel
    g.drawRoundedRectangle (area.reduced (1.5f), corner - 1.0f, 1.0f);
    if (screws && area.getWidth() > 90.0f && area.getHeight() > 60.0f)
        for (const float fx : { 0.0f, 1.0f })
            for (const float fy : { 0.0f, 1.0f })
                drawScrew (g, { area.getX() + 7.0f + fx * (area.getWidth() - 14.0f), area.getY() + 7.0f + fy * (area.getHeight() - 14.0f) }, 2.6f);
}

// The rim of a window, inside its area, as many displays are drawn to the edge of their component.
inline void drawBezel (juce::Graphics& g, juce::Rectangle<float> area, float corner)
{
    g.setColour (colours::brown);
    g.drawRoundedRectangle (area.reduced (0.75f), corner, 1.5f);
}

// A recessed display window, pale glass with a faint tint towards its edge and a bezel. Draw the content over it, then drawGlassOverlay.
inline void drawGlass (juce::Graphics& g, juce::Rectangle<float> area, float corner = 4.0f, juce::Colour tint = colours::accent)
{
    g.setColour (juce::Colours::white.withAlpha (0.70f)); // light catching the lower lip of the bezel
    g.fillRoundedRectangle (area.translated (0.0f, 1.0f), corner);
    g.setGradientFill (juce::ColourGradient (colours::glass, area.getCentreX(), area.getCentreY(), colours::glass.interpolatedWith (tint, 0.03f),
                                             area.getX(), area.getY(), true));
    g.fillRoundedRectangle (area, corner);
    drawBezel (g, area, corner);
}

// Over the content of a window: scan lines, the shadow of the bezel, and a streak of reflected light.
inline void drawGlassOverlay (juce::Graphics& g, juce::Rectangle<float> area, float corner = 4.0f, bool scanLines = true)
{
    juce::Path shape;
    shape.addRoundedRectangle (area, corner);
    g.saveState();
    g.reduceClipRegion (shape);
    if (scanLines)
    {
        g.setColour (colours::brown.withAlpha (0.035f));
        for (float y = area.getY() + 1.0f; y < area.getBottom(); y += 3.0f)
            g.fillRect (area.getX(), y, area.getWidth(), 1.0f);
    }
    for (int i = 0; i < 6; ++i) // the shadow the bezel casts on the glass, deepest at the edge
    {
        const float fade = 1.0f - static_cast<float> (i) / 6.0f;
        g.setColour (colours::brown.withAlpha (0.26f * fade * fade));
        g.drawRoundedRectangle (area.reduced (0.5f + static_cast<float> (i)), std::max (0.0f, corner - static_cast<float> (i)), 1.0f);
    }
    drawBezel (g, area, corner); // again: the content has been drawn over it
    g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.10f), area.getX(), area.getY(), juce::Colours::white.withAlpha (0.0f),
                                             area.getX() + area.getWidth() * 0.45f, area.getY() + area.getHeight() * 0.55f, false));
    g.fillRect (area);
    g.restoreState();
}

// An indicator lamp. Lit it glows; unlit it is a dull lens the colour of the metal.
inline void drawLamp (juce::Graphics& g, juce::Point<float> c, float radius, juce::Colour colour, bool lit = true)
{
    if (lit)
    {
        g.setGradientFill (juce::ColourGradient (colour.withAlpha (0.50f), c.x, c.y, colour.withAlpha (0.0f), c.x + radius * 2.8f, c.y, true));
        g.fillEllipse (juce::Rectangle<float> (radius * 5.6f, radius * 5.6f).withCentre (c));
    }
    g.setColour (colours::shade.withAlpha (0.65f));
    g.fillEllipse (juce::Rectangle<float> (radius * 2.0f + 2.4f, radius * 2.0f + 2.4f).withCentre (c));
    const auto body = juce::Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (c);
    g.setGradientFill (lit ? juce::ColourGradient (colour.brighter (1.1f), c.x - radius * 0.4f, c.y - radius * 0.5f, colour, c.x + radius, c.y + radius, true)
                           : juce::ColourGradient (colours::panelEdge.interpolatedWith (colour, 0.12f), c.x - radius * 0.4f, c.y - radius * 0.5f, colours::panelEdge.interpolatedWith (colour, 0.12f).darker (0.25f),
                                                   c.x + radius, c.y + radius, true));
    g.fillEllipse (body);
    g.setColour (juce::Colours::white.withAlpha (lit ? 0.55f : 0.35f)); // the glint
    g.fillEllipse (juce::Rectangle<float> (radius * 0.7f, radius * 0.5f).withCentre (c + juce::Point<float> (-radius * 0.3f, -radius * 0.45f)));
}

// A push switch: a cream cap that lights up in the pastel of `litColour` while it is on.
inline void drawPushButton (juce::Graphics& g, juce::Rectangle<float> area, bool lit, juce::Colour litColour, bool down = false, bool hover = false, bool enabled = true)
{
    constexpr float corner = 3.0f;
    area = area.reduced (0.5f);
    g.setColour (colours::shade.withAlpha (0.25f)); // the well it sits in
    g.fillRoundedRectangle (area.expanded (1.0f), corner + 1.0f);
    if (down)
        area = area.translated (0.0f, 1.0f);
    const auto cap = lit ? colours::lit (litColour) : colours::panel.interpolatedWith (colours::panelEdge, 0.45f);
    juce::Colour top = cap.brighter (0.20f), bottom = cap.darker (0.08f);
    if (hover && enabled)
    {
        top = top.brighter (0.12f);
        bottom = bottom.brighter (0.12f);
    }
    if (down)
        std::swap (top, bottom);
    g.setGradientFill (juce::ColourGradient (top, 0.0f, area.getY(), bottom, 0.0f, area.getBottom(), false));
    g.fillRoundedRectangle (area, corner);
    g.setColour (juce::Colours::white.withAlpha (down ? 0.10f : 0.60f));
    g.drawHorizontalLine (juce::roundToInt (area.getY() + 1.5f), area.getX() + corner, area.getRight() - corner);
    g.setColour (lit ? litColour : colours::brown);
    g.drawRoundedRectangle (area, corner, 1.0f);
    if (lit)
    {
        g.setColour (litColour.withAlpha (0.30f));
        g.drawRoundedRectangle (area.expanded (1.5f), corner + 1.5f, 1.5f);
    }
    if (!enabled)
    {
        g.setColour (colours::background.withAlpha (0.60f));
        g.fillRoundedRectangle (area, corner);
    }
}

// A rotary knob: lit scale ticks round it (up to the current position), a knurled brown body with a cream cap and a pointer.
inline void drawKnob (juce::Graphics& g, juce::Rectangle<float> area, float position, float startAngle, float endAngle, int numTicks, bool hover = false)
{
    const auto c = area.getCentre();
    const float outer = std::min (area.getWidth(), area.getHeight()) * 0.5f - 1.0f;
    const float body = outer - 5.5f;
    const auto dir = [] (float angle) { return juce::Point<float> (std::sin (angle), -std::cos (angle)); };

    for (int i = 0; i < numTicks; ++i)
    {
        const float t = numTicks > 1 ? static_cast<float> (i) / static_cast<float> (numTicks - 1) : 0.0f;
        const auto d = dir (startAngle + t * (endAngle - startAngle));
        const bool on = t <= position + 1.0e-4f;
        g.setColour (on ? colours::highlight : colours::dim.withAlpha (0.45f));
        g.drawLine (c.x + d.x * (outer - 3.5f), c.y + d.y * (outer - 3.5f), c.x + d.x * outer, c.y + d.y * outer, on ? 1.8f : 1.2f);
    }

    g.setColour (colours::shade.withAlpha (0.28f)); // drop shadow
    g.fillEllipse (juce::Rectangle<float> (body * 2.0f + 2.0f, body * 2.0f + 2.0f).withCentre (c + juce::Point<float> (0.0f, 1.8f)));
    g.setGradientFill (juce::ColourGradient (colours::brown.brighter (0.45f), c.x - body, c.y - body, colours::brown.darker (0.25f), c.x + body, c.y + body, false));
    g.fillEllipse (juce::Rectangle<float> (body * 2.0f, body * 2.0f).withCentre (c));
    for (int i = 0; i < 48; ++i) // knurling
    {
        const auto d = dir (static_cast<float> (i) * juce::MathConstants<float>::twoPi / 48.0f);
        g.setColour ((i % 2 == 0 ? colours::shade : colours::cream).withAlpha (0.28f));
        g.drawLine (c.x + d.x * body * 0.86f, c.y + d.y * body * 0.86f, c.x + d.x * body, c.y + d.y * body, 1.0f);
    }
    const float cap = body * 0.74f;
    g.setGradientFill (juce::ColourGradient (hover ? juce::Colours::white : colours::glass, c.x - cap, c.y - cap, colours::panelEdge, c.x + cap, c.y + cap, false));
    g.fillEllipse (juce::Rectangle<float> (cap * 2.0f, cap * 2.0f).withCentre (c));
    g.setColour (colours::shade.withAlpha (0.35f));
    g.drawEllipse (juce::Rectangle<float> (cap * 2.0f, cap * 2.0f).withCentre (c), 1.0f);

    const auto d = dir (startAngle + position * (endAngle - startAngle));
    g.setColour (juce::Colours::white.withAlpha (0.7f));
    g.drawLine (c.x + d.x * cap * 0.20f, c.y + d.y * cap * 0.20f + 1.0f, c.x + d.x * cap * 0.92f, c.y + d.y * cap * 0.92f + 1.0f, 3.0f);
    g.setColour (colours::text);
    g.drawLine (c.x + d.x * cap * 0.20f, c.y + d.y * cap * 0.20f, c.x + d.x * cap * 0.92f, c.y + d.y * cap * 0.92f, 2.2f);
}

// Small silkscreened caption.
inline void drawLabel (juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area, juce::Justification j = juce::Justification::left,
                       juce::Colour colour = colours::dim, float height = 10.5f)
{
    g.setFont (labelFont (height));
    g.setColour (colour);
    g.drawText (text.toUpperCase(), area, j);
}

// The control panel along the top of an editor: a plate a little in the shade with a groove under it.
inline void drawHeaderPlate (juce::Graphics& g, juce::Rectangle<float> header)
{
    fillMetal (g, header, colours::panel.interpolatedWith (colours::pink, 0.30f));
    g.setColour (colours::brown);
    g.fillRect (header.getX(), header.getBottom(), header.getWidth(), 2.0f);
    g.setColour (juce::Colours::white.withAlpha (0.55f));
    g.fillRect (header.getX(), header.getBottom() + 2.0f, header.getWidth(), 1.0f);
}

// The nameplate of a plugin: the wordmark engraved in deep pink, a second word silkscreened between two rules, a line of small
// print, and a lamp that says audio is arriving.
inline void drawNameplate (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& wordmarkText, const juce::String& secondWord,
                           const juce::String& smallPrint, bool signalPresent, float wordmarkHeight = 25.0f)
{
    const auto plate = area.toFloat();
    fillMetal (g, plate, colours::cream, 4.0f);
    g.setColour (colours::brown);
    g.drawRoundedRectangle (plate.reduced (0.5f), 4.0f, 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.60f));
    g.drawRoundedRectangle (plate.reduced (1.5f), 3.0f, 1.0f);
    drawScrew (g, { plate.getX() + 8.0f, plate.getCentreY() }, 2.6f);
    drawScrew (g, { plate.getRight() - 8.0f, plate.getCentreY() }, 2.6f);

    const auto words = area.reduced (18, 6);
    const auto wordmark = words.withHeight (30);
    const auto name = wordmarkText.toUpperCase();
    g.setFont (wordmarkFont (wordmarkHeight));
    g.setColour (colours::shade.withAlpha (0.18f)); // engraved: a shadow above, the lit edge below
    g.drawText (name, wordmark.translated (0, -1), juce::Justification::centred);
    g.setColour (juce::Colours::white.withAlpha (0.80f));
    g.drawText (name, wordmark.translated (0, 1), juce::Justification::centred);
    g.setColour (colours::highlight);
    g.drawText (name, wordmark, juce::Justification::centred);
    g.setColour (colours::text); // the second word, silkscreened between two rules
    g.setFont (labelFont (11.0f).withExtraKerningFactor (0.45f));
    const auto second = words.withTrimmedTop (30).withHeight (14);
    g.drawText (secondWord.toUpperCase(), second, juce::Justification::centred);
    g.setColour (colours::dim.withAlpha (0.5f));
    g.drawHorizontalLine (second.getCentreY(), static_cast<float> (second.getX()), static_cast<float> (second.getCentreX() - 38));
    g.drawHorizontalLine (second.getCentreY(), static_cast<float> (second.getCentreX() + 38), static_cast<float> (second.getRight()));
    drawLabel (g, smallPrint, words.withTrimmedTop (46).withTrimmedRight (14), juce::Justification::centredLeft, colours::dim, 8.0f);
    drawLamp (g, { static_cast<float> (words.getRight()) - 3.0f, static_cast<float> (words.getBottom()) - 6.0f }, 3.0f, colours::good, signalPresent);
}
} // namespace hw
} // namespace ui
