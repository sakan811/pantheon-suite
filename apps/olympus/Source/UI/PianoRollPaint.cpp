// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// PianoRollView: painting.

#include "PianoRollShared.h"

#include <algorithm>
#include <cmath>

namespace olympus::gui
{
using namespace roll;

namespace
{
bool isBlackKey (int pitch)
{
    const int n = ((pitch % 12) + 12) % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

juce::String pitchName (int pitch)
{
    static const char* const kNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int p = juce::jlimit (0, 127, pitch);
    const int octave = (p / 12) - 1;
    return juce::String (kNames[p % 12]) + juce::String (octave);
}
} // namespace

void PianoRollView::paint (juce::Graphics& g)
{
    const auto sp = snapshotPtr();
    const auto& s = *sp;
    const auto bounds = getLocalBounds();

    g.fillAll (colours::background);

    // Top toolbar
    const auto tb = toolbarBounds();
    ui::hw::fillMetal (g, tb.toFloat(), colours::panel);
    g.setColour (colours::brown.withAlpha (0.6f));
    g.fillRect (0, tb.getBottom() - 1, getWidth(), 1);

    const auto title = s.valid ? (s.trackName + "  \xe2\x80\x94  " + s.clip.name) : juce::String ("Piano Roll");
    const int titleW = juce::jmax (0, toolbarLeftEdge() - 18);
    if (titleW > 0)
        ui::hw::drawLabel (g, title, { 10, 0, titleW, kToolbarHeight },
                           juce::Justification::centredLeft, s.valid ? colours::text : colours::dim, 11.0f);

    const auto ruler = rulerBounds();
    const auto kb = keyboardBounds();
    const auto grid = noteGridBounds();
    const auto vel = velocityLaneBounds();

    // Left corner above piano keys
    ui::hw::fillMetal (g, juce::Rectangle<float> (0.0f, (float) kToolbarHeight, (float) kKeyWidth, (float) kRulerHeight),
                       colours::background);
    ui::hw::drawLabel (g, "PITCH", { 4, kToolbarHeight, kKeyWidth - 8, kRulerHeight }, juce::Justification::centred, colours::dim, 9.0f);

    // Beat ruler
    g.setColour (colours::background);
    g.fillRect (ruler);
    g.setColour (colours::brown.withAlpha (0.6f));
    g.fillRect (ruler.getX(), ruler.getBottom() - 1, ruler.getWidth(), 1);

    const auto& activeScale = kScales[juce::jlimit (0, kNumScales - 1, activeScaleIndex)];

    // Note grid background & rows
    g.setColour (colours::glass);
    g.fillRect (grid);
    if (grid.getHeight() > 0 && grid.getWidth() > 0)
    {
        g.saveState();
        g.reduceClipRegion (grid);

        for (int p = 127; p >= 0; --p)
        {
            const int y = pitchToY (p);
            if (y + kRowHeight < grid.getY() || y > grid.getBottom())
                continue;
            const bool black = isBlackKey (p);
            g.setColour (black ? colours::panel.interpolatedWith (colours::background, 0.5f) : colours::glass);
            g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
            if (activeScaleIndex > 0)
            {
                const int pc = ((p % 12) + 12) % 12;
                if (pc == activeScale.root)
                {
                    g.setColour (colours::highlight.withAlpha (0.07f));
                    g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
                }
                else if ((activeScale.mask & (1u << pc)) != 0u)
                {
                    g.setColour (colours::accent.withAlpha (0.045f));
                    g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
                }
                else
                {
                    g.setColour (colours::panelEdge.withAlpha (0.55f));
                    g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
                }
            }
            g.setColour ((p % 12 == 0) ? colours::panelEdge.withAlpha (0.85f) : colours::glassGrid.withAlpha (0.45f));
            g.drawHorizontalLine (y + kRowHeight - 1, (float) grid.getX(), (float) grid.getRight());
        }

        // Shade area past clip end
        const int clipEndX = juce::roundToInt (beatToX (clipBeats (s)));
        if (clipEndX < grid.getRight())
        {
            const int sx = juce::jmax (grid.getX(), clipEndX);
            g.setColour (colours::panelEdge.withAlpha (0.35f));
            g.fillRect (sx, grid.getY(), grid.getRight() - sx, grid.getHeight());
        }
        if (s.valid)
        {
            g.setColour (colours::highlight.withAlpha (0.85f));
            g.fillRect (clipEndX - 1, grid.getY(), 2, grid.getHeight());
        }

        // Grid lines
        const double step = juce::jmax (0.125, s.tempo.gridBeats (s.grid, s.tempo.samplesToBeats ((double) s.clip.start)));
        double drawStep = step;
        while (drawStep * pxPerBeat < 8.0)
            drawStep *= 2.0;
        // the map's bars, from the clip's start: the lines are the clip-relative beats of the absolute grid lines
        const double clipStartBeat = s.tempo.samplesToBeats ((double) s.clip.start);
        const double startBeat = juce::jmax (0.0, scrollBeats);
        const double endBeat = xToBeat (grid.getRight());
        for (const auto& line : s.tempo.gridLines (clipStartBeat + startBeat, clipStartBeat + endBeat + drawStep, drawStep))
        {
            const double b = line.beat - clipStartBeat;
            const int x = juce::roundToInt (beatToX (b));
            if (x < grid.getX() || x > grid.getRight()) continue;
            const bool isBar = line.isBar;
            const bool isBeat = std::abs (b - std::round (b)) < 1.0e-6;
            g.setColour (colours::dim.withAlpha (isBar ? 0.42f : isBeat ? 0.24f : 0.11f));
            g.drawVerticalLine (x, (float) grid.getY(), (float) grid.getBottom());
        }

        // Ghost notes from other MIDI tracks
        if (s.valid && showGhostNotes)
        {
            for (const auto& gn : s.ghostNotes)
            {
                const auto nr = noteRect (gn);
                if (nr.getRight() < grid.getX() || nr.getX() > grid.getRight()
                    || nr.getBottom() < grid.getY() || nr.getY() > grid.getBottom())
                    continue;
                g.setColour (colours::dim.withAlpha (0.14f));
                g.fillRoundedRectangle (nr.toFloat(), 2.0f);
                g.setColour (colours::dim.withAlpha (0.35f));
                g.drawRoundedRectangle (nr.toFloat().reduced (0.5f), 2.0f, 1.0f);
            }
        }

        // Notes
        if (s.valid)
        {
            for (int i = 0; i < (int) s.clip.notes.size(); ++i)
            {
                const auto& note = s.clip.notes[(size_t) i];
                const auto nr = noteRect (note);
                if (nr.getRight() < grid.getX() || nr.getX() > grid.getRight()
                    || nr.getBottom() < grid.getY() || nr.getY() > grid.getBottom())
                    continue;
                const bool sel = isSelected (i);
                const float velAlpha = 0.55f + 0.45f * ((float) juce::jlimit (1, 127, note.velocity) / 127.0f);
                const auto fill = (sel ? colours::pink : colours::mauve).withAlpha (velAlpha);
                g.setColour (fill);
                g.fillRoundedRectangle (nr.toFloat(), 2.5f);
                g.setColour (sel ? colours::highlight : colours::accent);
                g.drawRoundedRectangle (nr.toFloat().reduced (0.5f), 2.5f, sel ? 1.5f : 1.0f);
                if (nr.getWidth() >= 30)
                {
                    g.setFont (ui::labelFont (8.5f));
                    g.setColour (colours::lampInk);
                    g.drawText (pitchName (note.pitch), nr.reduced (3, 0), juce::Justification::centredLeft, false);
                }
            }
        }

        // Marquee selection rectangle
        if (mode == Mode::marquee && ! marqueeRect.isEmpty())
        {
            const auto mr = marqueeRect.toFloat();
            g.setColour (colours::highlight.withAlpha (0.14f));
            g.fillRect (mr);
            g.setColour (colours::highlight.withAlpha (0.8f));
            g.drawRect (mr, 1.0f);
        }
        g.restoreState();
    }

    // Ruler markings
    if (ruler.getWidth() > 0)
    {
        g.saveState();
        g.reduceClipRegion (ruler);
        const double clipStartBeat = s.tempo.samplesToBeats ((double) s.clip.start);
        const double startBeat = juce::jmax (0.0, scrollBeats);
        const double endBeat = xToBeat (ruler.getRight());
        g.setFont (ui::labelFont (9.5f));
        for (const auto& line : s.tempo.gridLines (clipStartBeat + startBeat, clipStartBeat + endBeat + 1.0, 1.0))
        {
            const double b = line.beat - clipStartBeat;
            const int x = juce::roundToInt (beatToX (b));
            if (x < ruler.getX() || x > ruler.getRight()) continue;
            const bool isBar = line.isBar;
            g.setColour (colours::dim.withAlpha (isBar ? 0.85f : 0.4f));
            g.drawVerticalLine (x, (float) (ruler.getBottom() - (isBar ? 12 : 6)), (float) ruler.getBottom());
            if (isBar)
                g.drawText (juce::String (line.bar), x + 3, ruler.getY() + 2, 36, ruler.getHeight() - 4, juce::Justification::centredLeft);
            else if (pxPerBeat >= 32.0)
                g.drawText (juce::String (line.beatInBar), x + 3, ruler.getY() + 4, 24, ruler.getHeight() - 6, juce::Justification::centredLeft);
        }
        if (s.valid)
        {
            const int clipEndX = juce::roundToInt (beatToX (clipBeats (s)));
            g.setColour (colours::highlight);
            g.fillRect (clipEndX - 1, ruler.getY(), 2, ruler.getHeight());
        }
        g.restoreState();
    }

    // Piano keyboard on left
    if (kb.getHeight() > 0)
    {
        g.saveState();
        g.reduceClipRegion (kb);
        g.setColour (colours::panel);
        g.fillRect (kb);
        for (int p = 127; p >= 0; --p)
        {
            const int y = pitchToY (p);
            if (y + kRowHeight < kb.getY() || y > kb.getBottom())
                continue;
            const bool black = isBlackKey (p);
            const bool active = (previewPitch == p);
            const auto keyColour = active ? colours::pink : (black ? colours::brown : colours::glass);
            g.setColour (keyColour);
            g.fillRect (kb.getX(), y, kb.getWidth() - 1, kRowHeight - 1);
            if (black && ! active)
            {
                g.setColour (colours::glass);
                g.fillRect (kb.getRight() - 16, y, 15, kRowHeight - 1);
            }
            g.setColour (colours::panelEdge);
            g.drawHorizontalLine (y + kRowHeight - 1, (float) kb.getX(), (float) kb.getRight());
            if (p % 12 == 0)
            {
                g.setFont (ui::labelFont (8.5f));
                g.setColour (active ? colours::lampInk : colours::text);
                g.drawText (pitchName (p), kb.getX() + 3, y, kb.getWidth() - 6, kRowHeight, juce::Justification::centredLeft);
            }
            if (activeScaleIndex > 0 && (((p % 12) + 12) % 12) == activeScale.root)
            {
                g.setColour (active ? colours::lampInk : colours::highlight.withAlpha (0.85f));
                g.fillEllipse ((float) (kb.getRight() - 10), (float) y + (float) kRowHeight * 0.5f - 2.5f, 5.0f, 5.0f);
            }
        }
        g.setColour (colours::brown.withAlpha (0.7f));
        g.fillRect (kb.getRight() - 1, kb.getY(), 1, kb.getHeight());
        g.restoreState();
    }

    // Velocity lane gutter & graph
    const int velTop = vel.getY();
    ui::hw::fillMetal (g, juce::Rectangle<float> (0.0f, (float) velTop, (float) kKeyWidth, (float) vel.getHeight()),
                       colours::background);
    ui::hw::drawLabel (g, "VEL", { 4, velTop, kKeyWidth - 8, vel.getHeight() }, juce::Justification::centred, colours::dim, 9.5f);
    g.setColour (colours::panelEdge);
    g.fillRect (0, velTop, bounds.getWidth(), 1);

    g.setColour (colours::glass);
    g.fillRect (vel);
    if (vel.getWidth() > 0 && vel.getHeight() > 0)
    {
        g.saveState();
        g.reduceClipRegion (vel);
        g.setColour (colours::glassGrid.withAlpha (0.5f));
        g.drawHorizontalLine (velToY (64), (float) vel.getX(), (float) vel.getRight());
        g.drawHorizontalLine (velToY (127), (float) vel.getX(), (float) vel.getRight());

        if (s.valid)
        {
            for (int i = 0; i < (int) s.clip.notes.size(); ++i)
            {
                const auto& note = s.clip.notes[(size_t) i];
                const int cx = juce::roundToInt (beatToX (note.startBeat));
                if (cx < vel.getX() - 8 || cx > vel.getRight() + 8)
                    continue;
                const int vy = velToY (note.velocity);
                const bool sel = isSelected (i);
                const auto c = sel ? colours::highlight : colours::accent;
                g.setColour (c.withAlpha (0.85f));
                g.drawVerticalLine (cx, (float) vy, (float) (vel.getBottom() - 4));
                g.fillRect (cx - 1, vy, 3, juce::jmax (2, vel.getBottom() - 4 - vy));
                g.setColour (c);
                g.fillEllipse ((float) cx - 4.0f, (float) vy - 4.0f, 8.0f, 8.0f);
                if (sel)
                {
                    g.setColour (colours::text);
                    g.drawEllipse ((float) cx - 4.0f, (float) vy - 4.0f, 8.0f, 8.0f, 1.0f);
                }
            }
        }
        if (mode == Mode::velocity)
        {
            const auto badge = juce::Rectangle<int> (vel.getRight() - 62, vel.getY() + 4, 56, 16);
            g.setColour (colours::glass.withAlpha (0.9f));
            g.fillRoundedRectangle (badge.toFloat(), 3.0f);
            g.setColour (colours::highlight.withAlpha (0.85f));
            g.drawRoundedRectangle (badge.toFloat(), 3.0f, 1.0f);
            g.setFont (ui::lcdFont (9.5f));
            g.setColour (colours::text);
            g.drawText ("VEL " + juce::String (lastVel), badge, juce::Justification::centred);
        }
        g.restoreState();
    }

    for (int lane = 0; controllerLaneShown() && lane < (int) lanes.size(); ++lane)
        paintControllerLane (g, s, lane);

    // Playhead across ruler, grid, and velocity lane (and the controller lane, when it is shown)
    const int phBottom = controllerLaneHeight() > 0 ? getHeight() : vel.getBottom();
    if (s.valid && s.tempo.sampleRate > 0.0)
    {
        const double phBeat = s.tempo.samplesToBeats (playhead) - s.tempo.samplesToBeats ((double) s.clip.start);
        if (phBeat >= 0.0)
        {
            const float phX = (float) beatToX (phBeat);
            if (phX >= (float) grid.getX() && phX <= (float) grid.getRight())
            {
                g.saveState();
                g.reduceClipRegion (juce::Rectangle<int> (grid.getX(), ruler.getY(), grid.getWidth(), phBottom - ruler.getY()));
                g.setColour (colours::text.withAlpha (0.85f));
                g.fillRect (phX - 0.75f, (float) ruler.getY(), 1.5f, (float) (phBottom - ruler.getY()));
                juce::Path cap;
                cap.addTriangle (phX - 4.5f, (float) ruler.getY(),
                                 phX + 4.5f, (float) ruler.getY(),
                                 phX, (float) (ruler.getY() + 7));
                g.fillPath (cap);
                g.restoreState();
            }
        }
    }
}

// One controller lane: its points as stems from the baseline (a pitch bend's is the centre, 0). The active lane's word is lit when there are several.
void PianoRollView::paintControllerLane (juce::Graphics& g, const PianoRollSnapshot& s, int lane)
{
    const auto ctl = controllerLaneBounds (lane);
    if (ctl.getHeight() <= 0) return;
    const auto control = laneControl (lane);
    const auto* usual = usualChoice (control);
    const bool isBend = control.kind == Kind::Bend, isActive = lane == activeLane;
    ui::hw::fillMetal (g, juce::Rectangle<float> (0.0f, (float) ctl.getY(), (float) kKeyWidth, (float) ctl.getHeight()),
                       colours::background);
    ui::hw::drawLabel (g, usual != nullptr ? juce::String (usual->tag) : "CC" + juce::String (control.number), { 4, ctl.getY(), kKeyWidth - 8, ctl.getHeight() }, juce::Justification::centred, isActive && lanes.size() > 1 ? colours::highlight : colours::dim, 9.5f);
    g.setColour (colours::panelEdge);
    g.fillRect (0, ctl.getY(), getWidth(), 1);

    g.setColour (colours::glass);
    g.fillRect (ctl);
    g.saveState();
    g.reduceClipRegion (ctl);
    const int baseline = ctrlValueToY (0, lane);
    g.setColour (colours::glassGrid.withAlpha (0.5f));
    g.drawHorizontalLine (ctrlValueToY (isBend ? 0 : 127, lane), (float) ctl.getX(), (float) ctl.getRight());
    g.drawHorizontalLine (baseline, (float) ctl.getX(), (float) ctl.getRight());
    if (s.valid)
    {
        if (isActive && mode == Mode::controllerRange && ! marqueeRect.isEmpty())
        {
            g.setColour (colours::highlight.withAlpha (0.14f));
            g.fillRect (marqueeRect);
            g.setColour (colours::highlight.withAlpha (0.8f));
            g.drawRect (marqueeRect, 1);
        }
        for (const auto& c : s.clip.controllers)
        {
            if (! isShownController (c, lane)) continue;
            const int cx = juce::roundToInt (beatToX (c.beat));
            if (cx < ctl.getX() - 8 || cx > ctl.getRight() + 8)
                continue;
            const int vy = ctrlValueToY (c.value, lane);
            const bool sel = isControllerSelected (c);
            const auto colour = sel ? colours::highlight : colours::accent;
            g.setColour (colour.withAlpha (0.85f));
            g.fillRect (cx - 1, juce::jmin (baseline, vy), 3, juce::jmax (2, std::abs (vy - baseline)));
            g.setColour (colour);
            g.fillEllipse ((float) cx - 3.5f, (float) vy - 3.5f, 7.0f, 7.0f);
            if (sel)
            {
                g.setColour (colours::text);
                g.drawEllipse ((float) cx - 4.0f, (float) vy - 4.0f, 8.0f, 8.0f, 1.0f);
            }
        }
    }
    g.restoreState();
}
} // namespace olympus::gui
