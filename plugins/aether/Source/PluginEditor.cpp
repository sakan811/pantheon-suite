// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The editor: its layout, and what each control is bound to.

#include "PluginEditor.h"

#include <pantheon/ui/Aspect.h>

using namespace aether;
namespace hw = ui::hw;

namespace
{
constexpr int headerHeight = 84;
constexpr int cellHeight = 108;
constexpr int kTimerHz = 30;
constexpr int kWidth = 968, kHeight = ui::editorHeightFor (kWidth); // 16:10, the kit's shape
constexpr int displayHeight = kHeight - (headerHeight + 10 + 8 + 2 * cellHeight + 8 + ui::kNoteStripHeight + 12); // the display takes what the rest leaves
constexpr auto kBelow = ui::Knob::Layout::below;
}

AetherEditor::AetherEditor (AetherProcessor& p)
    : AudioProcessorEditor (&p),
      preDelay (p.apvts, id::preDelay, "PRE-DELAY", "The gap before the reverb starts: 20 to 40 ms keeps a voice in front of it. Over 100 ms it is heard as an echo.", kBelow),
      size (p.apvts, id::size, "SIZE", "How far the walls are: a small space sounds tight and coloured, a large one open and slow to build. It does not change how long the sound rings: DECAY does.", kBelow),
      decay (p.apvts, id::decay, "DECAY", "The time the middle of the sound (250 Hz to 4 kHz) takes to fall by 60 dB. Shorten it until the tail is gone before the next phrase.", kBelow),
      lowRatio (p.apvts, id::lowRatio, "LOW X", "How long the bass rings, as a multiple of DECAY, under 250 Hz. Under 1 keeps a mix clean, over 1 is warm and large.", kBelow),
      highRatio (p.apvts, id::highRatio, "HIGH X", "How long the treble rings, as a multiple of DECAY, above 4 kHz. Air and soft walls take the treble first: 0.3 to 0.6 sounds natural.", kBelow),
      early (p.apvts, id::early, "EARLY", "The first reflections off the walls: they say how close they are. A plate has none.", kBelow),
      mod (p.apvts, id::mod, "MOD", "The tail moves a little, so it does not ring on one note. It costs some of the top. 0 % for drums and piano that must not waver.", kBelow),
      lowCut (p.apvts, id::lowCut, "LOW CUT", "Takes the bass out of the reverb (12 dB per octave). 150 to 300 Hz keeps the low end of a mix clear.", kBelow),
      highCut (p.apvts, id::highCut, "HIGH CUT", "Takes the treble out of the reverb (12 dB per octave): darker sits further back.", kBelow),
      duck (p.apvts, id::duck, "DUCK", "The most the reverb is turned down while the sound itself plays; it comes up in its gaps.", kBelow),
      width (p.apvts, id::width, "WIDTH", "The reverb's stereo width: 0 % in the middle, 100 % as it is, 200 % wider.", kBelow),
      mix (p.apvts, id::mix, "MIX", "Up to 50 % the reverb comes in under a whole sound; above it the sound leaves. 100 % is only reverb: for a send.", kBelow),
      type (p.apvts, id::type, "ROOM: small, with close walls. CHAMBER: small and dense. HALL: large and slow to build. PLATE: dense at once, with no walls."),
      presetBox (p, p.programs.user, presets(), "Everything is set by a preset: what it does not list goes back to its default."),
      undoButtons (p.apvts, *this),
      abButtons (p.ab),
      proc (p)
{
    setLookAndFeel (&look);
    for (auto* k : knobs())
        addAndMakeVisible (*k);
    for (auto* c : std::initializer_list<juce::Component*> { &type, &presetBox, &guideButton, &undoButtons, &abButtons })
        addAndMakeVisible (*c);
    startTimerHz (kTimerHz);
    setSize (kWidth, kHeight);
}

AetherEditor::~AetherEditor() { setLookAndFeel (nullptr); }

void AetherEditor::resized()
{
    auto bounds = getLocalBounds().reduced (12, 0);
    auto header = bounds.removeFromTop (headerHeight).withTrimmedTop (8).withTrimmedBottom (8);
    nameplate = header.removeFromLeft (250);
    guideButton.setBounds (header.removeFromRight (64).withSizeKeepingCentre (64, 28));
    header.removeFromLeft (20);
    const auto strip = header.withHeight (16).translated (0, -6);
    undoButtons.setBounds (strip.getX(), strip.getY(), ui::UndoButtons::kWidth, strip.getHeight());
    abButtons.setBounds (strip.getX() + ui::UndoButtons::kWidth + 10, strip.getY(), ui::AbButtons::kWidth, strip.getHeight());
    auto row = header.withTrimmedTop (28).withHeight (28);
    presetLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    presetBox.setBounds (row.removeFromLeft (160));
    row.removeFromLeft (12);
    modeLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    type.setBounds (row.removeFromLeft (120));

    bounds.removeFromTop (10);
    auto display = bounds.removeFromTop (displayHeight);
    pictureArea = display.removeFromLeft (display.getWidth() * 3 / 5);
    display.removeFromLeft (8);
    historyArea = display;
    bounds.removeFromTop (8);
    const auto all = knobs();
    for (int line = 0; line < 2; ++line)
    {
        auto cells = bounds.removeFromTop (cellHeight);
        const int cell = cells.getWidth() / 6;
        for (int i = 0; i < 6; ++i)
            if (const auto k = (size_t) (line * 6 + i); k < all.size())
                all[k]->setBounds (cells.removeFromLeft (cell));
    }
    noteStrip = bounds.withTrimmedTop (8).withHeight (ui::kNoteStripHeight);
}

AdviceInput AetherEditor::adviceInput() const { return { readParams (proc.apvts) }; }

// The fall of the bass, the middle and the treble from a click, and its first reflections, against time.
void AetherEditor::drawDecay (juce::Graphics& g) const
{
    const auto p = readParams (proc.apvts);
    const auto times = decayTimes (p);
    const auto glass = pictureArea.toFloat();
    hw::drawGlass (g, glass, 4.0f, colours::accent);
    const auto r = glass.reduced (14.0f, 18.0f).withTrimmedLeft (22.0f);
    const double start = 0.001 * p.preDelayMs, span = 1.05 * (start + std::max (times.low, times.mid));
    const auto xOf = [&] (double s) { return r.getX() + r.getWidth() * (float) (s / span); };
    const auto yOf = [&] (double db) { return r.getY() + r.getHeight() * (float) juce::jlimit (0.0, 1.0, db / -60.0); };
    g.setFont (ui::lcdFont (9.5f));
    for (int d = 0; d >= -60; d -= 12)
    {
        g.setColour (colours::glassGrid);
        g.drawHorizontalLine ((int) yOf (d), r.getX(), r.getRight());
        g.setColour (colours::dim);
        g.drawText (juce::String (d), juce::Rectangle<float> (glass.getX() + 4.0f, yOf (d) - 7.0f, 26.0f, 14.0f), juce::Justification::centredRight);
    }
    double grid = 0.01;
    for (const double m : { 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0 })
        if (span / (grid = m) <= 8.0) break;
    for (double t = grid; t < span; t += grid)
    {
        g.setColour (colours::glassGrid);
        g.drawVerticalLine ((int) xOf (t), r.getY(), r.getBottom());
        g.setColour (colours::dim);
        g.drawText (juce::String (t, grid < 0.1 ? 2 : 1) + " s", juce::Rectangle<float> (xOf (t) - 24.0f, r.getBottom() + 2.0f, 48.0f, 11.0f), juce::Justification::centred);
    }
    const double level = p.early * kTypes[(size_t) p.type].earlyLevel;
    if (level > 0.001)
        for (size_t c = 0; c < 2; ++c)
            for (size_t k = 0; k < kTaps; ++k)
            {
                const float x = xOf (start + 0.001 * kTapAt[c][k] * kTypes[(size_t) p.type].earlyMs * sizeFactor (p.size));
                g.setColour (colours::text.withAlpha (0.55f));
                g.drawLine (x, yOf (20.0 * std::log10 (std::max (1.0e-3, level * std::abs (kTapGain[c][k])))), x, r.getBottom(), 1.2f);
            }
    const auto fall = [&] (double seconds, juce::Colour colour, const juce::String& name, int row)
    {
        g.setColour (colour);
        g.drawLine (xOf (start), yOf (0.0), xOf (start + seconds), yOf (-60.0), 1.8f);
        g.setFont (ui::lcdFont (12.0f));
        g.drawText (name + "  " + juce::String (seconds, 2) + " s", juce::Rectangle<float> (r.getRight() - 156.0f, r.getY() + 2.0f + 15.0f * (float) row, 150.0f, 14.0f), juce::Justification::centredRight);
    };
    fall (times.low, colours::warn, "BASS", 0);
    fall (times.mid, colours::accent, "MIDDLE", 1);
    fall (times.high, colours::text, "TREBLE", 2);
    hw::drawLabel (g, "HOW A CLICK DIES AWAY", { (int) glass.getX() + 36, (int) glass.getY() + 4, 260, 11 }, juce::Justification::left, colours::dim, 8.0f);
    hw::drawGlassOverlay (g, glass, 4.0f, false);
}

void AetherEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    hw::drawHeaderPlate (g, getLocalBounds().removeFromTop (headerHeight).toFloat());
    hw::drawNameplate (g, nameplate, gui::kProjectWord, gui::kPluginWord, "Reverb", history.nowDb() > -50.0f, 25.0f);
    hw::drawLabel (g, "Preset", presetLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Type", modeLabel, juce::Justification::left, colours::dim, 9.0f);
    ui::drawNoteStrip (g, noteStrip, notes());
    drawDecay (g);
    const auto ducked = shownDuck > 0.05f ? "   DUCK -" + juce::String (shownDuck, 1) + " dB" : juce::String();
    history.draw (g, historyArea.toFloat(), "THE REVERB, LAST 8 S" + ducked, colours::highlight);
}

void AetherEditor::timerCallback()
{
    history.push (proc.engine.wetMeter.exchange (0.0f));
    const float duckNow = proc.engine.duckMeter.exchange (0.0f);
    shownDuck = duckNow >= shownDuck ? duckNow : std::max (duckNow, shownDuck - 24.0f / (float) kTimerHz);
    presetBox.sync();
    repaint();
}
