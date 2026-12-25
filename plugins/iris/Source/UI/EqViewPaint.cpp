// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Paints the equaliser's display: the glass, the grid, the traces, the curves, the nodes, the region strip and the status pills.

#include "EqView.h"

namespace iris::gui
{
void EqView::paint (juce::Graphics& g)
{
    const auto window = getLocalBounds().toFloat();
    ui::hw::drawGlass (g, window, 4.0f, colours::highlight);

    const auto plot = plotArea();
    const auto bands = readParams (apvts).bands;
    const auto crossover = crossovers();

    g.saveState();
    g.reduceClipRegion (plot.toNearestInt());
    drawRegionShading (g, plot, crossover);
    drawGrid (g, plot);
    drawTrace (g, plot, inTrace, colours::dim.withAlpha (0.7f), colours::dim.withAlpha (0.12f));
    drawTrace (g, plot, outTrace, colours::text.withAlpha (0.85f), colours::text.withAlpha (0.10f));
    if (masking.hearsOther()) // as soon as there is something on the sidechain: the trace is how you know it arrived
        drawTrace (g, plot, sideTrace, colours::accent.withAlpha (0.55f), juce::Colours::transparentBlack);
    drawClashes (g, plot);
    drawReference (g, plot);
    drawCurves (g, plot, bands);
    drawResonances (g);
    drawNodes (g, plot, bands);
    g.restoreState();

    drawAxisLabels (g, plot);
    drawStrip (g, crossover);
    drawSoloPill (g, plot);
    drawReferencePill (g, plot);
    drawMaskingPill (g, plot);
    ui::hw::drawGlassOverlay (g, window, 4.0f, true);
}

void EqView::drawGrid (juce::Graphics& g, juce::Rectangle<float> plot) const
{
    g.setColour (colours::glassGrid);
    for (float f : { 50.f, 100.f, 200.f, 500.f, 1000.f, 2000.f, 5000.f, 10000.f })
        g.drawVerticalLine ((int) xOf (f), plot.getY(), plot.getBottom());

    const float scale = gainScale.value(), step = scale <= 6.0f ? 3.0f : (scale <= 12.0f ? 6.0f : 12.0f);
    for (float db = step; db < scale + 0.01f; db += step)
        for (float sign : { 1.0f, -1.0f })
            g.drawHorizontalLine ((int) gainY (sign * db), plot.getX(), plot.getRight());

    g.setColour (colours::dim.withAlpha (0.45f)); // 0 dB
    g.drawHorizontalLine ((int) gainY (0.0), plot.getX(), plot.getRight());
}

void EqView::drawAxisLabels (juce::Graphics& g, juce::Rectangle<float> plot) const
{
    g.setFont (juce::FontOptions (10.0f));
    g.setColour (colours::dim);
    for (float f : { 20.f, 50.f, 100.f, 200.f, 500.f, 1000.f, 2000.f, 5000.f, 10000.f, 20000.f })
    {
        const auto text = f >= 1000.f ? juce::String (f / 1000.f, 0) + "k" : juce::String ((int) f);
        const int x = (int) xOf (f) + 3;
        g.drawText (text, std::min (x, (int) plot.getRight() - 28), (int) plot.getBottom() - 14, 28, 12, juce::Justification::left);
    }

    const float scale = gainScale.value(), step = scale <= 6.0f ? 3.0f : (scale <= 12.0f ? 6.0f : 12.0f);
    for (float db = 0.0f; db < scale - 0.01f; db += step) // the end lines have no label: it would sit on the edge of the glass
        for (float sign : { 1.0f, -1.0f })
        {
            if (db == 0.0f && sign < 0.0f)
                continue;
            const auto text = db == 0.0f ? juce::String ("0") : (sign > 0 ? "+" : "-") + juce::String ((int) db);
            g.drawText (text, (int) plot.getRight() - 30, (int) gainY (sign * db) - 12, 26, 12, juce::Justification::right);
        }
}

void EqView::drawTrace (juce::Graphics& g, juce::Rectangle<float> plot, const pdsp::SpectrumAnalyzer& analyzer, juce::Colour line, juce::Colour fill) const
{
    juce::Path path;
    const int width = (int) plot.getWidth();
    const float binHz = (float) analyzer.binFrequency (1);

    for (int px = 0; px <= width; ++px)
    {
        const float f0 = FreqAxis::toHz ((float) px / (float) width), f1 = FreqAxis::toHz ((float) (px + 1) / (float) width);
        // Narrower than a bin: interpolate. Wider: show the strongest bin the pixel covers.
        const float db = (f1 - f0) < binHz ? analyzer.levelAtFrequency (0.5 * (f0 + f1)) : analyzer.peakInRange (f0, f1);
        const float x = plot.getX() + (float) px, y = spectrumY (db);
        if (px == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
    }

    juce::Path filled (path);
    filled.lineTo (plot.getRight(), plot.getBottom());
    filled.lineTo (plot.getX(), plot.getBottom());
    filled.closeSubPath();
    g.setColour (fill);
    g.fillPath (filled);
    g.setColour (line);
    g.strokePath (path, juce::PathStrokeType (1.2f));
}

void EqView::drawRegionShading (juce::Graphics& g, juce::Rectangle<float> plot, const std::array<double, numCrossovers>& xo) const
{
    const unsigned mask = engine.monitor.regions.load();
    if (mask == 0)
        return;
    for (int r = 0; r < numRegions; ++r)
    {
        const float x0 = r == 0 ? plot.getX() : xOf ((float) xo[(size_t) r - 1]);
        const float x1 = r == numRegions - 1 ? plot.getRight() : xOf ((float) xo[(size_t) r]);
        const bool lit = (mask & (1u << r)) != 0;
        g.setColour (lit ? colours::highlight.withAlpha (0.09f) : colours::panelEdge.withAlpha (0.38f));
        g.fillRect (x0, plot.getY(), x1 - x0, plot.getHeight());
    }
}

EqView::ChannelCurves EqView::computeCurves (juce::Rectangle<float> plot, const std::array<BandParams, maxBands>& bands) const
{
    constexpr int step = 2;
    const int points = (int) plot.getWidth() / step + 2;
    ChannelCurves c;
    for (auto& v : c.db)
        v.assign ((size_t) points, 0.0f);

    for (int i = 0; i < maxBands; ++i)
    {
        const auto& b = bands[(size_t) i];
        if (! b.on)
            continue;
        c.any = true;
        c.own[0] = c.own[0] || b.place == Placement::left;
        c.own[1] = c.own[1] || b.place == Placement::right;
        c.own[2] = c.own[2] || b.place == Placement::mid;
        c.own[3] = c.own[3] || b.place == Placement::side;

        // Stereo bands shape left, right, mid and side alike.
        const bool toL = touchesLeft (b.place) || b.place == Placement::stereo, toR = touchesRight (b.place);
        const bool toM = touchesMid (b.place) || b.place == Placement::stereo, toS = touchesSide (b.place) || b.place == Placement::stereo;

        BandFilter filter;
        const double dyn = engine.dynamicDb[i].load (std::memory_order_relaxed);
        filter.configure (b.type, sampleRate, b.freq, b.q, std::clamp (b.gainDb + dyn, -36.0, 36.0), orderForSlope (b.slope));
        for (int p = 0; p < points; ++p)
        {
            const double hz = FreqAxis::toHz ((float) (p * step) / plot.getWidth());
            const float db = (float) (20.0 * std::log10 (std::max (filter.magnitudeAt (sampleRate, hz), 1.0e-9)));
            if (toL) c.db[0][(size_t) p] += db;
            if (toR) c.db[1][(size_t) p] += db;
            if (toM) c.db[2][(size_t) p] += db;
            if (toS) c.db[3][(size_t) p] += db;
        }
    }
    return c;
}

juce::Path EqView::pathOf (juce::Rectangle<float> plot, const std::vector<float>& db) const
{
    juce::Path path;
    for (size_t p = 0; p < db.size(); ++p)
    {
        const float x = juce::jmin (plot.getRight(), plot.getX() + (float) (p * 2)), y = gainY (db[p]);
        if (p == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
    }
    return path;
}

void EqView::drawCurves (juce::Graphics& g, juce::Rectangle<float> plot, const std::array<BandParams, maxBands>& bands) const
{
    const auto curves = computeCurves (plot, bands);
    if (! curves.any)
        return;

    // The selected band's own curve, filled to the 0 dB line.
    if (bands[(size_t) selected].on)
    {
        const auto& b = bands[(size_t) selected];
        ChannelCurves single;
        auto only = bands;
        for (int i = 0; i < maxBands; ++i)
            only[(size_t) i].on = i == selected;
        single = computeCurves (plot, only);
        const auto& v = single.db[b.place == Placement::right ? 1 : (b.place == Placement::mid ? 2 : (b.place == Placement::side ? 3 : 0))];
        auto path = pathOf (plot, v);
        path.lineTo (plot.getRight(), gainY (0.0));
        path.lineTo (plot.getX(), gainY (0.0));
        path.closeSubPath();
        g.setColour (forPlacement (b.place).withAlpha (0.16f));
        g.fillPath (path);
    }

    const bool anyOwn = std::any_of (curves.own.begin(), curves.own.end(), [] (bool v) { return v; });
    const auto draw = [&] (const std::vector<float>& v, juce::Colour colour, bool thick)
    {
        g.setColour (colours::glass.withAlpha (0.85f));
        g.strokePath (pathOf (plot, v), juce::PathStrokeType (thick ? 3.6f : 3.0f));
        g.setColour (colour);
        g.strokePath (pathOf (plot, v), juce::PathStrokeType (thick ? 2.0f : 1.6f));
    };

    if (! anyOwn)
    {
        draw (curves.db[0], colours::highlight, true);
        return;
    }
    const bool showLR = curves.own[0] || curves.own[1], showMS = curves.own[2] || curves.own[3];
    if (showLR) { draw (curves.db[0], forPlacement (Placement::left), false); draw (curves.db[1], forPlacement (Placement::right), false); }
    if (showMS) { draw (curves.db[2], forPlacement (Placement::mid), false);  draw (curves.db[3], forPlacement (Placement::side), false); }
    if (! showLR && ! showMS)
        draw (curves.db[0], colours::highlight, true);
}

void EqView::drawNodes (juce::Graphics& g, juce::Rectangle<float>, const std::array<BandParams, maxBands>& bands) const
{
    const int soloed = engine.monitor.soloBand.load();
    const int hovered = nodeAt (hover);

    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < maxBands; ++i)
        {
            const auto& b = bands[(size_t) i];
            if (! b.on || (i == selected) != (pass == 1))
                continue;

            const auto colour = forPlacement (b.place);
            const auto c = nodePosition (b);

            // A dynamic band: its resting gain, the range it can move through, and where it is now.
            if (b.isDynamic())
            {
                const float y0 = gainY (b.gainDb), y1 = gainY (b.gainDb + b.dyn.rangeDb);
                const float live = gainY (b.gainDb + engine.dynamicDb[i].load (std::memory_order_relaxed));
                g.setColour (colours::text.withAlpha (0.25f));
                g.drawLine (c.x, y0, c.x, y1, 5.0f);
                g.setColour (colour.withAlpha (0.8f));
                g.drawLine (c.x, y0, c.x, y1, 1.5f);
                g.setColour (colours::text);
                g.fillRect (c.x - 5.0f, y1 - 1.0f, 10.0f, 2.0f);
                g.setColour (colours::lampInk);
                g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ c.x, live }));
            }

            const bool isSelected = i == selected, lit = i == hovered || isSelected;
            g.setColour (colours::shade.withAlpha (0.35f));
            g.fillEllipse (juce::Rectangle<float> (nodeRadius * 2.0f + 3.0f, nodeRadius * 2.0f + 3.0f).withCentre (c + juce::Point<float> (0.0f, 1.0f)));
            g.setGradientFill (juce::ColourGradient (colours::lit (colour).brighter (lit ? 0.6f : 0.2f), c.x - 3.0f, c.y - 4.0f, colours::lit (colour).darker (0.12f), c.x + 5.0f, c.y + 6.0f, true));
            g.fillEllipse (juce::Rectangle<float> (nodeRadius * 2.0f, nodeRadius * 2.0f).withCentre (c));
            g.setColour (colour);
            g.drawEllipse (juce::Rectangle<float> (nodeRadius * 2.0f, nodeRadius * 2.0f).withCentre (c), 1.5f);
            if (isSelected || i == soloed)
            {
                g.setColour (i == soloed ? colours::highlight : colours::text);
                g.drawEllipse (juce::Rectangle<float> (nodeRadius * 2.0f + 4.0f, nodeRadius * 2.0f + 4.0f).withCentre (c), i == soloed ? 2.0f : 1.2f);
            }
            g.setColour (colours::lampInk);
            g.setFont (ui::labelFont (10.5f));
            g.drawText (juce::String (i + 1), juce::Rectangle<float> (nodeRadius * 2.0f, nodeRadius * 2.0f).withCentre (c).toNearestInt(), juce::Justification::centred, false);

            if (b.place != Placement::stereo)
            {
                g.setColour (colour);
                g.setFont (ui::labelFont (9.0f));
                g.drawText (placementLetter (b.place), juce::Rectangle<float> (14.0f, 12.0f).withCentre (c + juce::Point<float> (0.0f, -nodeRadius - 8.0f)).toNearestInt(), juce::Justification::centred, false);
            }
        }
}

void EqView::drawStrip (juce::Graphics& g, const std::array<double, numCrossovers>& xo) const
{
    namespace hw = ui::hw;
    const auto strip = stripArea();
    const unsigned mask = engine.monitor.regions.load();
    const int overBoundary = stripArea().contains (hover) ? boundaryAt (hover.x) : -1;
    const int overRegion = stripArea().contains (hover) && overBoundary < 0 ? regionAt (hover.x) : -1;

    for (int r = 0; r < numRegions; ++r)
    {
        const float x0 = r == 0 ? strip.getX() : xOf ((float) xo[(size_t) r - 1]);
        const float x1 = r == numRegions - 1 ? strip.getRight() : xOf ((float) xo[(size_t) r]);
        const auto cell = juce::Rectangle<float> (x0 + 1.5f, strip.getY(), x1 - x0 - 3.0f, strip.getHeight());
        const bool lit = (mask & (1u << r)) != 0;

        hw::drawPushButton (g, cell, lit, colours::highlight, false, r == overRegion);
        g.setColour (lit ? colours::lampInk : colours::text);
        g.setFont (ui::labelFont (10.0f));
        const juce::String name = juce::String (regionName (r)).toUpperCase();
        g.drawText (cell.getWidth() > 70.0f ? name : (cell.getWidth() > 30.0f ? name.substring (0, 3) : juce::String()), cell.toNearestInt(), juce::Justification::centred, false);
    }

    // The handles: where the crossovers are.
    for (int k = 0; k < numCrossovers; ++k)
    {
        const float x = xOf ((float) xo[(size_t) k]);
        const bool active = k == overBoundary || (drag.kind == Drag::boundary && drag.index == k);
        juce::Path grip;
        grip.addTriangle (x - 4.0f, strip.getY() - 1.0f, x + 4.0f, strip.getY() - 1.0f, x, strip.getY() + 5.0f);
        g.setColour (active ? colours::text : colours::dim);
        g.fillPath (grip);
        if (active)
        {
            const auto hz = xo[(size_t) k];
            g.setColour (colours::glass);
            const auto tip = juce::Rectangle<float> (62.0f, 16.0f).withCentre ({ x, strip.getY() - 14.0f });
            g.fillRoundedRectangle (tip, 3.0f);
            g.setColour (colours::highlight);
            g.setFont (ui::lcdFont (11.0f));
            g.drawText (hz < 1000.0 ? juce::String (juce::roundToInt (hz)) + " Hz" : juce::String (hz / 1000.0, 2) + " kHz", tip.toNearestInt(), juce::Justification::centred, false);
        }
    }
}

juce::String EqView::soloSummary() const
{
    juce::StringArray parts;
    const int band = engine.monitor.soloBand.load();
    if (band >= 0)
        parts.add ("BAND " + juce::String (band + 1) + (engine.monitor.soloKind.load() == (int) SoloKind::curve ? " CURVE" : " REGION"));
    const unsigned mask = engine.monitor.regions.load();
    for (int r = 0; r < numRegions; ++r)
        if (mask & (1u << r))
            parts.add (juce::String (regionName (r)).toUpperCase());
    return "SOLO  " + parts.joinIntoString (" + ");
}

void EqView::drawSoloPill (juce::Graphics& g, juce::Rectangle<float> plot) const
{
    if (! anySolo())
        return;
    const auto text = soloSummary();
    const auto font = ui::labelFont (10.0f);
    constexpr float lampSpace = 24.0f, clearSpace = 52.0f;
    const float textWidth = juce::GlyphArrangement::getStringWidth (font, text);
    const float width = juce::jmin (plot.getWidth() - 12.0f, textWidth + lampSpace + clearSpace);
    const auto pill = juce::Rectangle<float> (plot.getX() + 6.0f, plot.getY() + 5.0f, width, 18.0f);
    g.setColour (colours::glass.withAlpha (0.9f));
    g.fillRoundedRectangle (pill, 9.0f);
    g.setColour (colours::highlight.withAlpha (0.7f));
    g.drawRoundedRectangle (pill, 9.0f, 1.0f);
    ui::hw::drawLamp (g, { pill.getX() + 11.0f, pill.getCentreY() }, 3.5f, colours::highlight, true);
    g.setFont (font);
    g.setColour (colours::highlight);
    g.drawText (text, pill.withTrimmedLeft (lampSpace).withTrimmedRight (clearSpace).toNearestInt(), juce::Justification::centredLeft, false);
    g.setColour (colours::dim);
    g.drawText ("CLEAR", pill.withTrimmedLeft (pill.getWidth() - clearSpace).toNearestInt(), juce::Justification::centred, false);
}

juce::Rectangle<float> EqView::statusPillRect (juce::Rectangle<float> plot, const juce::String& text, bool atRight, float y)
{
    const float width = juce::jmin (plot.getWidth() - 12.0f, juce::GlyphArrangement::getStringWidth (ui::labelFont (10.0f), text) + 30.0f);
    return { atRight ? plot.getRight() - width - 6.0f : plot.getX() + 6.0f, y, width, 18.0f };
}

void EqView::drawStatusPill (juce::Graphics& g, juce::Rectangle<float> plot, const juce::String& text, bool lit, bool atRight, float y)
{
    const auto font = ui::labelFont (10.0f);
    const auto pill = statusPillRect (plot, text, atRight, y);
    const auto colour = lit ? colours::highlight : colours::accent;
    g.setColour (colours::glass.withAlpha (0.9f));
    g.fillRoundedRectangle (pill, 9.0f);
    g.setColour (colour.withAlpha (0.7f));
    g.drawRoundedRectangle (pill, 9.0f, 1.0f);
    ui::hw::drawLamp (g, { pill.getX() + 11.0f, pill.getCentreY() }, 3.5f, colour, lit);
    g.setFont (font);
    g.setColour (colour);
    g.drawText (text, pill.withTrimmedLeft (22.0f).toNearestInt(), juce::Justification::centredLeft, false);
}
} // namespace iris::gui
