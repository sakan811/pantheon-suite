// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "../MidiTools.h"
#include "LampButton.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <pantheon/ui/HardwareLookAndFeel.h>

#include <array>
#include <memory>

namespace olympus::gui
{
// The step sequencer of the piano roll's Steps dialog: a pitch and a row of steps per lane. A click takes a step from rest to hit to accent and
// back; a drag gives every step it crosses what the first one got. It holds patterns as text ('x', 'X', '.'), which is what stepNotes reads.
class StepGrid : public juce::Component
{
public:
    static constexpr int kRows = 8, kMaxSteps = 64, kRowHeight = 22, kPitchWidth = 52, kWidth = 500;

    StepGrid()
    {
        static const char* const pitches[kRows] = { "C2", "D2", "D#2", "F#2", "A#2", "A2", "C#3", "D#3" };
        for (int r = 0; r < kRows; ++r)
        {
            auto& box = pitch[(size_t) r];
            box.setText (pitches[r], false);
            box.setInputRestrictions (4);
            box.setTooltip ("The lane's pitch: a note name (C4 is 60) or a number 0-127.");
            addAndMakeVisible (box);
            pattern[(size_t) r] = juce::String::repeatedString (".", kMaxSteps);
        }
        setSize (kWidth, kRows * kRowHeight);
    }

    int steps() const { return shown; }
    void setSteps (int n) { shown = juce::jlimit (1, kMaxSteps, n); repaint(); }

    void setLane (int row, const juce::String& pitchText, const juce::String& text)
    {
        if (! juce::isPositiveAndBelow (row, kRows)) return;
        pitch[(size_t) row].setText (pitchText, false);
        pattern[(size_t) row] = text.substring (0, kMaxSteps).paddedRight ('.', kMaxSteps);
        repaint();
    }
    juce::String pitchText (int row) const { return pitch[(size_t) row].getText(); }
    juce::String patternText (int row) const { return pattern[(size_t) row].substring (0, shown); }
    bool hasHits (int row) const { return patternText (row).containsAnyOf ("xX"); }

    juce::Rectangle<int> cell (int row, int step) const
    {
        const int w = getWidth() - kPitchWidth;
        const int x0 = kPitchWidth + step * w / shown, x1 = kPitchWidth + (step + 1) * w / shown;
        return { x0, row * kRowHeight, x1 - x0, kRowHeight };
    }

    void resized() override
    {
        for (int r = 0; r < kRows; ++r) pitch[(size_t) r].setBounds (0, r * kRowHeight + 1, kPitchWidth - 6, kRowHeight - 2);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (colours::glass);
        g.fillRect (getLocalBounds().withTrimmedLeft (kPitchWidth));
        for (int r = 0; r < kRows; ++r)
            for (int s = 0; s < shown; ++s)
            {
                const auto box = cell (r, s).reduced (1);
                const auto c = pattern[(size_t) r][s];
                g.setColour (c == 'X' ? colours::highlight : c == 'x' ? colours::accent : colours::glassGrid.withAlpha ((s / 4) % 2 == 0 ? 0.55f : 0.3f));
                g.fillRect (box);
            }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        int r = 0, s = 0;
        painting = 0;
        if (! at (e.getPosition(), r, s)) return;
        const auto c = pattern[(size_t) r][s];
        painting = c == 'x' ? 'X' : c == 'X' ? '.' : 'x';
        paintRow = r;
        put (r, s);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        int r = 0, s = 0;
        if (painting != 0 && at (e.getPosition(), r, s)) put (paintRow, s);   // it stays in its lane
    }
    void mouseUp (const juce::MouseEvent&) override { painting = 0; }

private:
    bool at (juce::Point<int> p, int& row, int& step) const
    {
        if (p.x < kPitchWidth || p.x >= getWidth()) return false;
        row = juce::jlimit (0, kRows - 1, p.y / kRowHeight);
        for (step = 0; step < shown; ++step)
            if (p.x < cell (0, step).getRight()) return true;
        return false;
    }
    void put (int row, int step)
    {
        auto& t = pattern[(size_t) row];
        t = t.substring (0, step) + juce::String::charToString (painting) + t.substring (step + 1);
        repaint();
    }

    std::array<juce::TextEditor, kRows> pitch;
    std::array<juce::String, kRows> pattern;
    int shown = 16, paintRow = 0;
    juce::juce_wchar painting = 0;
};
} // namespace olympus::gui
